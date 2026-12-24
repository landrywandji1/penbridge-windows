#include "Video.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincodec.h>
#include <objbase.h>
#include <ocidl.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <thread>
#include <vector>

#include "AppState.h"
#include "Log.h"
#include "Monitors.h"

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

using Microsoft::WRL::ComPtr;

namespace video {

static std::atomic<bool>   g_running{false};
static std::thread         g_thread;
static std::atomic<SOCKET> g_listen{INVALID_SOCKET};
static std::atomic<SOCKET> g_client{INVALID_SOCKET};

static const int kFrameIntervalMs = 50;   // ~20 fps cap

// Quality levels. level 0=High, 1=Medium, 2=Low.
//   High:   native resolution capped at 2560 long side, JPEG q 0.85
//   Medium: 1920 long side,                             JPEG q 0.75
//   Low:    1280 long side,                             JPEG q 0.60
// NOTE: this is an MJPEG path (one JPEG per frame) chosen for simplicity. A
// future H.264 / Media Foundation encoder would deliver full native resolution
// at a fraction of this bandwidth; MJPEG trades bandwidth for simplicity.
static void levelParams(int level, int& longCap, float& jpeg) {
    switch (level) {
        case 2:  longCap = 1280; jpeg = 0.60f; break;   // Low
        case 1:  longCap = 1920; jpeg = 0.75f; break;   // Medium
        default: longCap = 2560; jpeg = 0.85f; break;   // High
    }
}

// Capture the chosen monitor into a 32bpp BGRA buffer, downscaled so the long
// side is at most longCap (HALFTONE filtering keeps the downscale crisp).
static bool captureMonitor(int monIndex, int longCap,
                           std::vector<std::uint8_t>& bgra, int& outW, int& outH) {
    RECT r = monitors::targetRect(monIndex);
    int sw = r.right - r.left, sh = r.bottom - r.top;
    if (sw <= 0 || sh <= 0) return false;

    double scale = 1.0;
    int longSide = sw > sh ? sw : sh;
    if (longCap > 0 && longSide > longCap) scale = (double)longCap / longSide;
    int dw = (int)(sw * scale); if (dw < 1) dw = 1;
    int dh = (int)(sh * scale); if (dh < 1) dh = 1;

    HDC screen = GetDC(nullptr);
    if (!screen) return false;
    HDC mem = CreateCompatibleDC(screen);
    if (!mem) { ReleaseDC(nullptr, screen); return false; }

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = dw;
    bi.bmiHeader.biHeight = -dh;   // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = false;
    if (dib && bits) {
        HGDIOBJ old = SelectObject(mem, dib);
        SetStretchBltMode(mem, HALFTONE);
        SetBrushOrgEx(mem, 0, 0, nullptr);
        if (StretchBlt(mem, 0, 0, dw, dh, screen, r.left, r.top, sw, sh, SRCCOPY)) {
            bgra.resize((size_t)dw * dh * 4);
            memcpy(bgra.data(), bits, bgra.size());
            outW = dw; outH = dh;
            ok = true;
        }
        SelectObject(mem, old);
    }
    if (dib) DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return ok;
}

// Cheap sampled hash to detect unchanged frames.
static std::uint64_t frameHash(const std::vector<std::uint8_t>& b) {
    std::uint64_t h = 1469598103934665603ULL;
    for (size_t i = 0; i < b.size(); i += 64) {
        h ^= b[i];
        h *= 1099511628211ULL;
    }
    h ^= b.size();
    return h;
}

// JPEG-encode a BGRA buffer via WIC at the given quality. Returns bytes, empty
// on failure.
static std::vector<std::uint8_t> encodeJpeg(IWICImagingFactory* wic,
                                            const std::vector<std::uint8_t>& bgra,
                                            int w, int h, float quality) {
    std::vector<std::uint8_t> out;
    if (!wic) return out;

    ComPtr<IWICBitmap> src;
    if (FAILED(wic->CreateBitmapFromMemory(
            w, h, GUID_WICPixelFormat32bppBGRA, w * 4,
            (UINT)bgra.size(), const_cast<BYTE*>(bgra.data()), src.GetAddressOf())))
        return out;

    ComPtr<IStream> stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, stream.GetAddressOf())))
        return out;

    ComPtr<IWICBitmapEncoder> enc;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, enc.GetAddressOf())))
        return out;
    if (FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return out;

    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    if (FAILED(enc->CreateNewFrame(frame.GetAddressOf(), props.GetAddressOf())))
        return out;

    PROPBAG2 opt{};
    opt.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
    VARIANT v{}; v.vt = VT_R4; v.fltVal = quality;
    props->Write(1, &opt, &v);

    if (FAILED(frame->Initialize(props.Get()))) return out;
    if (FAILED(frame->SetSize(w, h))) return out;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
    frame->SetPixelFormat(&fmt);
    if (FAILED(frame->WriteSource(src.Get(), nullptr))) return out;
    if (FAILED(frame->Commit())) return out;
    if (FAILED(enc->Commit())) return out;

    // Pull bytes out of the HGLOBAL stream.
    HGLOBAL hg = nullptr;
    if (FAILED(GetHGlobalFromStream(stream.Get(), &hg)) || !hg) return out;
    STATSTG stat{};
    if (FAILED(stream->Stat(&stat, STATFLAG_NONAME))) return out;
    SIZE_T sz = (SIZE_T)stat.cbSize.QuadPart;
    void* p = GlobalLock(hg);
    if (p && sz > 0) {
        out.resize(sz);
        memcpy(out.data(), p, sz);
    }
    if (p) GlobalUnlock(hg);
    return out;
}

static bool sendAll(SOCKET s, const std::uint8_t* data, size_t n) {
    size_t sent = 0;
    while (sent < n) {
        int k = send(s, (const char*)data + sent, (int)(n - sent), 0);
        if (k == SOCKET_ERROR) return false;
        sent += (size_t)k;
    }
    return true;
}

static bool sendFrame(SOCKET s, const std::vector<std::uint8_t>& jpeg) {
    std::uint32_t len = (std::uint32_t)jpeg.size();
    std::uint8_t hdr[4] = {
        (std::uint8_t)(len >> 24), (std::uint8_t)(len >> 16),
        (std::uint8_t)(len >> 8),  (std::uint8_t)(len)};        // big-endian
    if (!sendAll(s, hdr, 4)) return false;
    return sendAll(s, jpeg.data(), jpeg.size());
}

// True if a new connection is waiting on the listen socket (so we can preempt a
// stale video client when the tablet reconnects and re-enters mirror).
static bool listenHasPending() {
    SOCKET ls = g_listen.load();
    if (ls == INVALID_SOCKET) return false;
    fd_set rfds; FD_ZERO(&rfds); FD_SET(ls, &rfds);
    timeval to{0, 0};
    return select(0, &rfds, nullptr, nullptr, &to) > 0 && FD_ISSET(ls, &rfds);
}

static void streamToClient(SOCKET cs, IWICImagingFactory* wic) {
    AppState& st = AppState::get();
    { std::lock_guard<std::mutex> lk(st.mutex()); st.videoClientConnected = true; }
    if (st.hwndStatus) PostMessageW(st.hwndStatus, WM_PB_STATUS, 0, 0);
    logp::line(L"video: client connected (mirror streaming)");

    std::uint64_t lastHash = 0;
    std::vector<std::uint8_t> bgra;

    // Adaptive (Auto) state. level: 0=High, 1=Medium, 2=Low. Start at Medium and
    // let the loop climb to High on a fast link or fall to Low on a slow one.
    int  level = 1;
    int  consecutiveGood = 0;   // frames sent comfortably under budget
    int  framesSinceChange = 0; // cooldown so levels don't oscillate
    const int   kBudgetMs = kFrameIntervalMs;         // one frame's send budget
    const DWORD kRttDownMs = 180;                      // RTT that biases downward
    const int   kStepUpStreak = 18;                    // ~1s of good frames
    const int   kCooldown = 18;                        // min frames between changes

    while (g_running.load()) {
        Mode mode; int mon; int qmode; int rtt;
        {
            std::lock_guard<std::mutex> lk(st.mutex());
            mode = st.mode;
            mon = st.mirrorMonitorIndex;
            qmode = st.mirrorQuality;   // 0=Auto,1=High,2=Medium,3=Low
            rtt = st.latencyMs;
        }
        // Close the video client when the control channel leaves mirror mode.
        if (mode != Mode::Mirror) break;
        // Preempt: a reconnecting tablet opens a fresh video socket — drop this
        // (possibly stale) one so run() can accept the new client.
        if (listenHasPending()) { logp::line(L"video: new client pending, dropping current"); break; }

        bool autoMode = (qmode == 0);
        int effLevel = autoMode ? level : (qmode - 1);   // 1->0,2->1,3->2
        if (effLevel < 0) effLevel = 0;
        if (effLevel > 2) effLevel = 2;

        // Publish the live level for the status window ("Auto (High)" etc.).
        { std::lock_guard<std::mutex> lk(st.mutex()); st.mirrorActiveLevel = effLevel; }

        int longCap; float jpegQ;
        levelParams(effLevel, longCap, jpegQ);

        DWORD t0 = GetTickCount();
        int w = 0, h = 0;
        if (captureMonitor(mon, longCap, bgra, w, h)) {
            std::uint64_t hsh = frameHash(bgra);
            if (hsh != lastHash) {            // skip unchanged frames
                lastHash = hsh;
                std::vector<std::uint8_t> jpeg = encodeJpeg(wic, bgra, w, h, jpegQ);
                if (!jpeg.empty()) {
                    // One frame at a time: time how long the full send takes.
                    DWORD s0 = GetTickCount();
                    if (!sendFrame(cs, jpeg)) break;   // client gone
                    DWORD sendMs = GetTickCount() - s0;

                    if (autoMode) {
                        ++framesSinceChange;
                        bool rttBad = (rtt >= 0 && (DWORD)rtt >= kRttDownMs);
                        if ((int)sendMs > kBudgetMs || rttBad) {
                            // Link can't sustain target fps here: step down.
                            consecutiveGood = 0;
                            if (level < 2 && framesSinceChange >= 5) {
                                ++level; framesSinceChange = 0;
                            }
                        } else if ((int)sendMs < kBudgetMs / 2 && !rttBad) {
                            // Comfortably under budget: step up after a good streak.
                            if (++consecutiveGood >= kStepUpStreak &&
                                framesSinceChange >= kCooldown) {
                                if (level > 0) { --level; framesSinceChange = 0; }
                                consecutiveGood = 0;
                            }
                        } else {
                            consecutiveGood = 0;
                        }
                    }
                }
            }
        }
        DWORD elapsed = GetTickCount() - t0;
        if (elapsed < (DWORD)kFrameIntervalMs)
            Sleep(kFrameIntervalMs - elapsed);   // fps cap; drop stale frames
    }

    { std::lock_guard<std::mutex> lk(st.mutex()); st.videoClientConnected = false; }
    if (st.hwndStatus) PostMessageW(st.hwndStatus, WM_PB_STATUS, 0, 0);
    logp::line(L"video: client disconnected");
}

static void run(int port) {
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    ComPtr<IWICImagingFactory> wic;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                     IID_PPV_ARGS(wic.GetAddressOf()));

    SOCKET ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls == INVALID_SOCKET) { CoUninitialize(); WSACleanup(); return; }
    g_listen = ls;
    BOOL reuse = TRUE;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((u_short)port);
    if (bind(ls, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR ||
        listen(ls, 1) == SOCKET_ERROR) {
        closesocket(ls); g_listen = INVALID_SOCKET;
        CoUninitialize(); WSACleanup(); return;
    }

    while (g_running.load()) {
        fd_set rfds; FD_ZERO(&rfds); FD_SET(ls, &rfds);
        timeval to{0, 500 * 1000};
        if (select(0, &rfds, nullptr, nullptr, &to) <= 0) continue;
        if (!FD_ISSET(ls, &rfds)) continue;

        SOCKET cs = accept(ls, nullptr, nullptr);
        if (cs == INVALID_SOCKET) continue;
        g_client = cs;

        // Disable Nagle for lower latency on frame sends.
        BOOL nodelay = TRUE;
        setsockopt(cs, IPPROTO_TCP, TCP_NODELAY, (const char*)&nodelay, sizeof(nodelay));

        streamToClient(cs, wic.Get());

        closesocket(cs);
        g_client = INVALID_SOCKET;
    }

    closesocket(ls);
    g_listen = INVALID_SOCKET;
    CoUninitialize();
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

}  // namespace video
