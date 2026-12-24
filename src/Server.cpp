#include "Server.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include "AppState.h"
#include "Log.h"
#include "Monitors.h"
#include "PenInject.h"
#include "Protocol.h"
#include "version.h"
#include "nlohmann/json.hpp"

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "iphlpapi.lib")

using nlohmann::json;

namespace server {

static std::atomic<bool> g_running{false};
static std::thread       g_thread;
static std::atomic<SOCKET> g_listen{INVALID_SOCKET};
static std::atomic<SOCKET> g_client{INVALID_SOCKET};

// --- helpers ------------------------------------------------------------

static long long epochMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch())
        .count();
}

static void postStatus() {
    AppState& st = AppState::get();
    if (st.hwndStatus) PostMessageW(st.hwndStatus, WM_PB_STATUS, 0, 0);
}
static void postWbDirty() {
    AppState& st = AppState::get();
    if (st.hwndWhiteboard) PostMessageW(st.hwndWhiteboard, WM_PB_WB_DIRTY, 0, 0);
}
static void postModeChanged() {
    AppState& st = AppState::get();
    if (st.hwndStatus) PostMessageW(st.hwndStatus, WM_PB_MODE, 0, 0);
    if (st.hwndWhiteboard) PostMessageW(st.hwndWhiteboard, WM_PB_MODE, 0, 0);
}

static bool sendAll(SOCKET s, const std::string& data) {
    size_t sent = 0;
    while (sent < data.size()) {
        int n = send(s, data.data() + sent, (int)(data.size() - sent), 0);
        if (n == SOCKET_ERROR) return false;
        sent += (size_t)n;
    }
    return true;
}

// Minimal base64 decoder (RFC 4648, ignores whitespace).
static std::vector<std::uint8_t> base64Decode(const std::string& in) {
    static int T[256];
    static bool init = false;
    if (!init) {
        for (int i = 0; i < 256; ++i) T[i] = -1;
        const char* a =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; i < 64; ++i) T[(unsigned char)a[i]] = i;
        init = true;
    }
    std::vector<std::uint8_t> out;
    int val = 0, bits = -8;
    for (unsigned char c : in) {
        if (c == '=' ) break;
        int d = T[c];
        if (d < 0) continue;  // skip non-base64 (newlines, etc.)
        val = (val << 6) | d;
        bits += 6;
        if (bits >= 0) {
            out.push_back((std::uint8_t)((val >> bits) & 0xFF));
            bits -= 8;
        }
    }
    return out;
}

// --- LAN IPv4 discovery -------------------------------------------------

std::string lanIPv4() {
    std::string best = "0.0.0.0";
    ULONG bufLen = 16 * 1024;
    std::vector<char> buf(bufLen);
    auto* addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
    ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                  GAA_FLAG_SKIP_DNS_SERVER;
    DWORD r = GetAdaptersAddresses(AF_INET, flags, nullptr, addrs, &bufLen);
    if (r == ERROR_BUFFER_OVERFLOW) {
        buf.resize(bufLen);
        addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
        r = GetAdaptersAddresses(AF_INET, flags, nullptr, addrs, &bufLen);
    }
    if (r != NO_ERROR) return best;

    for (auto* a = addrs; a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp) continue;
        if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
            auto* sa = reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr);
            if (sa->sin_family != AF_INET) continue;
            char ip[INET_ADDRSTRLEN] = {0};
            inet_ntop(AF_INET, &sa->sin_addr, ip, sizeof(ip));
            std::string s = ip;
            if (s.rfind("169.254.", 0) == 0) continue;  // link-local
            if (s == "127.0.0.1") continue;
            // Prefer a private-range address.
            if (s.rfind("192.168.", 0) == 0 || s.rfind("10.", 0) == 0 ||
                s.rfind("172.", 0) == 0) {
                return s;
            }
            best = s;
        }
    }
    return best;
}

// --- message dispatch ---------------------------------------------------

// Returns false to close the connection (denied pairing).
static bool dispatch(SOCKET sock, const json& j) {
    AppState& st = AppState::get();
    std::string t = j.value("t", "");

    if (t == "hello") {
        std::string code = j.value("code", "");
        std::string dev = j.value("device", "?");
        std::string ver = j.value("ver", "?");
        bool ok;
        {
            std::lock_guard<std::mutex> lk(st.mutex());
            ok = (code == st.pairingCode);
            if (ok) {
                st.connected = true;
                st.deviceName = dev;
                st.clientVer = ver;
                st.latencyMs = 0;
            }
        }
        if (!ok) {
            sendAll(sock, proto::denyLine("bad_code"));
            return false;
        }
        std::string pc;
        { std::lock_guard<std::mutex> lk(st.mutex()); pc = st.pcName; }
        sendAll(sock, proto::welcomeLine(pc, PENBRIDGE_VERSION_NAME));
        postStatus();
        return true;
    }

    if (t == "ping") {
        long long ts = j.value("ts", (long long)0);
        sendAll(sock, proto::pongLine(ts));
        // One-way latency estimate (assumes LAN clocks are roughly NTP-synced).
        long long now = epochMs();
        long long lat = now - ts;
        if (lat < 0) lat = 0;
        if (lat > 100000) lat = -1;  // clocks not comparable -> unknown
        { std::lock_guard<std::mutex> lk(st.mutex()); st.latencyMs = (int)lat; }
        postStatus();
        return true;
    }

    if (t == "mode") {
        std::string m = j.value("mode", "whiteboard");
        // Accept "home", "whiteboard", "graphics", "mirror". "home" returns to
        // the (idle) whiteboard receiver state. Any non-mirror mode stops the
        // mirror capture: the video thread observes st.mode and closes its
        // client when it is no longer Mode::Mirror.
        Mode newMode = (m == "graphics") ? Mode::Graphics
                     : (m == "mirror")   ? Mode::Mirror
                                         : Mode::Whiteboard;  // "whiteboard"/"home"/other
        { std::lock_guard<std::mutex> lk(st.mutex()); st.mode = newMode; }
        // Both graphics and mirror modes inject a synthetic pen: create the
        // synthetic pointer device now (not at startup).
        if (newMode == Mode::Graphics || newMode == Mode::Mirror) {
            peninject::ensureDevice();
            if (newMode == Mode::Mirror) {
                int idx; { std::lock_guard<std::mutex> lk(st.mutex()); idx = st.mirrorMonitorIndex; }
                RECT mr = monitors::targetRect(idx);
                wchar_t buf[160];
                wsprintfW(buf, L"mode=mirror: capture+pen monitor idx=%d rect=(%d,%d %dx%d)",
                          idx, mr.left, mr.top, mr.right - mr.left, mr.bottom - mr.top);
                logp::line(buf);
            } else {
                logp::line(L"mode=graphics: ensuring pen device");
            }
        } else {
            peninject::destroyDevice();
        }
        postModeChanged();
        postStatus();
        return true;
    }

    if (t == "mirror_monitor") {
        int idx = j.value("index", -1);
        { std::lock_guard<std::mutex> lk(st.mutex()); st.mirrorMonitorIndex = idx; }
        postStatus();
        return true;
    }

    // ---- Whiteboard drawing ----
    if (t == "stroke_start") {
        long long id = j.value("id", (long long)0);
        std::string tool = j.value("tool", "pen");
        if (tool == "eraser") {
            // Track the active eraser; its points erase ink instead of drawing.
            std::lock_guard<std::mutex> lk(st.mutex());
            st.eraserActive = true;
            st.eraserId = id;
            return true;
        }
        Stroke s;
        s.id = id;
        s.page = j.value("page", 0);
        s.tool = (tool == "marker") ? Tool::Marker
               : (tool == "highlighter") ? Tool::Highlighter
               : Tool::Pen;
        s.rgb = proto::parseColor(j.value("color", "#111111"));
        // A stroke_start for an id seen before (Android's redo) simply re-adds a
        // fresh stroke; findStroke() returns the most-recent match, so later pts
        // land on this new one.
        std::lock_guard<std::mutex> lk(st.mutex());
        st.strokes.push_back(std::move(s));
        return true;
    }
    if (t == "pts") {
        long long id = j.value("id", (long long)0);
        std::lock_guard<std::mutex> lk(st.mutex());
        if (st.eraserActive && id == st.eraserId) {
            // Eraser path: clear ink under each point (radius scales with pressure).
            if (j.contains("p") && j["p"].is_array()) {
                for (const auto& p : j["p"]) {
                    if (p.is_array() && p.size() >= 2) {
                        float x = p[0].get<float>();
                        float y = p[1].get<float>();
                        float pr = p.size() >= 3 ? p[2].get<float>() : 0.5f;
                        if (pr < 0.f) pr = 0.f; if (pr > 1.f) pr = 1.f;
                        float radius = 0.018f * (0.6f + pr);  // ~0.011..0.029 of page
                        st.eraseAt(x, y, radius, st.currentPage);
                    }
                }
            }
            postWbDirty();
            return true;
        }
        Stroke* s = st.findStroke(id);
        if (s && j.contains("p") && j["p"].is_array()) {
            for (const auto& p : j["p"]) {
                if (p.is_array() && p.size() >= 2) {
                    float x = p[0].get<float>();
                    float y = p[1].get<float>();
                    float pr = p.size() >= 3 ? p[2].get<float>() : 0.5f;
                    s->pts.push_back({x, y, pr});
                }
            }
        }
        postWbDirty();
        return true;
    }
    if (t == "stroke_end") {
        long long id = j.value("id", (long long)0);
        std::lock_guard<std::mutex> lk(st.mutex());
        if (st.eraserActive && id == st.eraserId) st.eraserActive = false;
        return true;
    }
    if (t == "clear") {
        int page = j.value("page", 0);
        { std::lock_guard<std::mutex> lk(st.mutex()); st.clearPage(page); }
        postWbDirty();
        return true;
    }
    if (t == "undo") {
        { std::lock_guard<std::mutex> lk(st.mutex()); st.undoLast(); }
        postWbDirty();
        return true;
    }
    if (t == "page") {
        int page = j.value("page", 0);
        { std::lock_guard<std::mutex> lk(st.mutex()); st.currentPage = page; }
        postWbDirty();
        return true;
    }
    if (t == "laser") {
        std::lock_guard<std::mutex> lk(st.mutex());
        st.laserOn = true;
        st.laserX = j.value("x", 0.5f);
        st.laserY = j.value("y", 0.5f);
        postWbDirty();
        return true;
    }
    if (t == "laser_off") {
        { std::lock_guard<std::mutex> lk(st.mutex()); st.laserOn = false; }
        postWbDirty();
        return true;
    }

    // ---- Document mode (PDF / image page bitmaps) ----
    if (t == "doc_open") {
        std::lock_guard<std::mutex> lk(st.mutex());
        st.docMode = true;
        st.docName = j.value("name", "");
        st.docPages = j.value("pages", 0);
        st.currentPage = 0;
        postWbDirty();
        return true;
    }
    if (t == "doc_page") {
        int page = j.value("page", 0);
        DocPage dp;
        dp.w = j.value("w", 0);
        dp.h = j.value("h", 0);
        std::string b64 = j.value("img", "");
        dp.jpeg = base64Decode(b64);
        std::lock_guard<std::mutex> lk(st.mutex());
        dp.stamp = ++st.docStampSeq;
        st.docPageCache[page] = std::move(dp);
        postWbDirty();
        return true;
    }
    if (t == "doc_close") {
        std::lock_guard<std::mutex> lk(st.mutex());
        st.docMode = false;
        st.docPageCache.clear();
        st.docName.clear();
        st.docPages = 0;
        postWbDirty();
        return true;
    }

    // ---- Graphics-tablet pen injection ----
    if (t == "pen") {
        std::string phase = j.value("phase", "move");
        float x = j.value("x", 0.5f);
        float y = j.value("y", 0.5f);
        float pr = j.value("pr", 0.0f);
        int tilt = j.value("tilt", 0);
        peninject::Phase ph =
            (phase == "hover") ? peninject::Phase::Hover
          : (phase == "down")  ? peninject::Phase::Down
          : (phase == "up")    ? peninject::Phase::Up
                               : peninject::Phase::Move;
        Mode curMode; int graphicsTarget; int mirrorIdx;
        {
            std::lock_guard<std::mutex> lk(st.mutex());
            curMode = st.mode;
            graphicsTarget = st.targetMonitorIndex;
            mirrorIdx = st.mirrorMonitorIndex;
        }
        // Graphics and mirror modes share the SAME injection code; only the
        // target monitor differs. In mirror mode the pen MUST land on exactly
        // the monitor being captured/shown, so resolve the mirror monitor rect
        // from the same stable enumeration the capture uses and inject onto it.
        if (curMode == Mode::Mirror) {
            peninject::ensureDevice();
            RECT mr = monitors::targetRect(mirrorIdx);
            peninject::injectRect(ph, x, y, pr, tilt, mr);
        } else if (curMode == Mode::Graphics) {
            peninject::ensureDevice();
            peninject::inject(ph, x, y, pr, tilt, graphicsTarget);
        } else {
            logp::line(L"pen event ignored (not in graphics/mirror mode)");
        }
        return true;
    }

    return true;  // unknown message: ignore
}

// Reset all per-connection state when a client goes away. Returning mode to
// Whiteboard (idle) also makes the mirror video thread drop its client and stop
// capturing. The whiteboard board content is kept; only transient per-session
// state is cleared.
static void resetConnectionState() {
    AppState& st = AppState::get();
    {
        std::lock_guard<std::mutex> lk(st.mutex());
        st.connected = false;
        st.deviceName.clear();
        st.clientVer.clear();
        st.latencyMs = -1;
        st.laserOn = false;
        st.eraserActive = false;     // drop any in-progress eraser stroke
        st.mode = Mode::Whiteboard;  // idle; stops mirror capture/video push
    }
    peninject::destroyDevice();
    postStatus();
    postWbDirty();
}

// --- accept + serve loop (one client at a time; keeps listening forever) ----
//
// A single select() watches BOTH the listen socket and the current client so
// that: (a) the server never stops serving when a client drops, (b) a new
// (reconnecting) client is accepted immediately and the previous — possibly
// half-open — connection is dropped, and (c) the handshake re-runs for the new
// client. This is what makes the Android app's auto-reconnect work cleanly.
static void run(int port) {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return;

    SOCKET ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls == INVALID_SOCKET) { WSACleanup(); return; }
    g_listen = ls;

    BOOL reuse = TRUE;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((u_short)port);
    if (bind(ls, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR) {
        closesocket(ls); g_listen = INVALID_SOCKET; WSACleanup(); return;
    }
    if (listen(ls, 1) == SOCKET_ERROR) {
        closesocket(ls); g_listen = INVALID_SOCKET; WSACleanup(); return;
    }
    logp::line(L"control server listening on 7788");

    SOCKET client = INVALID_SOCKET;
    std::string buf;
    buf.reserve(64 * 1024);
    char tmp[16 * 1024];

    auto dropClient = [&](const wchar_t* why) {
        if (client != INVALID_SOCKET) {
            logp::line(why);
            closesocket(client);
            client = INVALID_SOCKET;
            g_client = INVALID_SOCKET;
            buf.clear();
            resetConnectionState();
        }
    };

    while (g_running.load()) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(ls, &rfds);
        if (client != INVALID_SOCKET) FD_SET(client, &rfds);
        timeval to{0, 500 * 1000};
        int sel = select(0, &rfds, nullptr, nullptr, &to);
        if (sel < 0) { dropClient(L"control: select error, dropping client"); continue; }
        if (sel == 0) continue;

        // New (possibly reconnecting) client: take it, drop any previous one.
        if (FD_ISSET(ls, &rfds)) {
            SOCKET cs = accept(ls, nullptr, nullptr);
            if (cs != INVALID_SOCKET) {
                if (client != INVALID_SOCKET)
                    dropClient(L"control: new client connecting, dropping previous");
                BOOL nodelay = TRUE;
                setsockopt(cs, IPPROTO_TCP, TCP_NODELAY, (const char*)&nodelay, sizeof(nodelay));
                client = cs;
                g_client = cs;
                buf.clear();
                logp::line(L"control: client connected (awaiting hello)");
            }
        }

        // Data from the current client.
        if (client != INVALID_SOCKET && FD_ISSET(client, &rfds)) {
            int n = recv(client, tmp, sizeof(tmp), 0);
            if (n == 0) { dropClient(L"control: client disconnected"); continue; }
            if (n == SOCKET_ERROR) { dropClient(L"control: recv error, dropping client"); continue; }

            buf.append(tmp, (size_t)n);
            bool deny = false;
            size_t nl;
            while ((nl = buf.find('\n')) != std::string::npos) {
                std::string line = buf.substr(0, nl);
                buf.erase(0, nl + 1);
                if (line.empty()) continue;
                json j;
                try { j = json::parse(line); }
                catch (...) { continue; }  // skip malformed line
                if (!dispatch(client, j)) { deny = true; break; }
            }
            if (buf.size() > 16 * 1024 * 1024) buf.clear();  // guard runaway
            if (deny) dropClient(L"control: pairing denied, dropping client");
        }
    }

    if (client != INVALID_SOCKET) closesocket(client);
    g_client = INVALID_SOCKET;
    closesocket(ls);
    g_listen = INVALID_SOCKET;
    WSACleanup();
}

bool start(int port) {
    if (g_running.load()) return false;
    g_running = true;
    g_thread = std::thread(run, port);
    return true;
}

void stop() {
    if (!g_running.load()) return;
    g_running = false;
    SOCKET c = g_client.exchange(INVALID_SOCKET);
    if (c != INVALID_SOCKET) closesocket(c);
    SOCKET l = g_listen.exchange(INVALID_SOCKET);
    if (l != INVALID_SOCKET) closesocket(l);
    if (g_thread.joinable()) g_thread.join();
}

}  // namespace server
