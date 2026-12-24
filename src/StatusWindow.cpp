#include "StatusWindow.h"

#include <windows.h>
#include <exception>
#include <string>
#include <vector>

#include "AppState.h"
#include "Config.h"
#include "Log.h"
#include "Monitors.h"
#include "Protocol.h"
#include "Qr.h"
#include "Updater.h"
#include "Whiteboard.h"
#include "version.h"

namespace statuswin {

static const wchar_t* kClass = L"PenBridgeStatus";

#define IDC_MONITOR   1001
#define IDC_SHOW      1002
#define IDC_FULL      1003
#define IDC_UPDATE    1004
#define IDC_STOP      1005
#define IDC_MIRRORMON 1006
#define IDC_MIRRORQ   1007

static HFONT g_fTitle = nullptr, g_fCode = nullptr, g_fNorm = nullptr, g_fSmall = nullptr;
static std::vector<MonitorInfo> g_mons;

static HFONT makeFont(int h, int weight) {
    return CreateFontW(h, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
}

static void populateMonitorCombo(HWND combo, bool mirror) {
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)L"Primary monitor (auto)");
    g_mons = monitors::enumerate();
    for (const auto& m : g_mons)
        SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)m.name.c_str());
    AppState& st = AppState::get();
    int sel = 0;
    {
        std::lock_guard<std::mutex> lk(st.mutex());
        int idx = mirror ? st.mirrorMonitorIndex : st.targetMonitorIndex;
        if (idx >= 0 && idx < (int)g_mons.size()) sel = idx + 1;
    }
    SendMessageW(combo, CB_SETCURSEL, sel, 0);
}

static void drawLabelValue(HDC hdc, int x, int& y, const wchar_t* label,
                           const std::wstring& value, COLORREF valueColor) {
    SetTextColor(hdc, RGB(110, 110, 120));
    SelectObject(hdc, g_fSmall);
    TextOutW(hdc, x, y, label, (int)wcslen(label));
    y += 18;
    SetTextColor(hdc, valueColor);
    SelectObject(hdc, g_fNorm);
    TextOutW(hdc, x, y, value.c_str(), (int)value.size());
    y += 30;
}

static void paint(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc; GetClientRect(hwnd, &rc);
    HBRUSH bg = CreateSolidBrush(RGB(248, 249, 251));
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);
    SetBkMode(hdc, TRANSPARENT);

    AppState& st = AppState::get();
    bool connected; std::string dev; int lat; Mode mode;
    std::string code, ip; int port;
    {
        std::lock_guard<std::mutex> lk(st.mutex());
        connected = st.connected; dev = st.deviceName; lat = st.latencyMs;
        mode = st.mode; code = st.pairingCode; ip = st.lanIp; port = st.port;
    }

    int x = 24, y = 20;
    SetTextColor(hdc, RGB(20, 24, 32));
    SelectObject(hdc, g_fTitle);
    TextOutW(hdc, x, y, L"PenBridge", 9);
    SelectObject(hdc, g_fSmall);
    SetTextColor(hdc, RGB(120, 120, 130));
    std::wstring ver = L"v" + proto::utf8to16(PENBRIDGE_VERSION_NAME);
    TextOutW(hdc, x + 120, y + 12, ver.c_str(), (int)ver.size());
    y += 52;

    // Connection
    std::wstring connStr;
    COLORREF connCol;
    if (connected) {
        connStr = L"\x25CF Connected";
        if (!dev.empty()) connStr += L" \x2014 " + proto::utf8to16(dev);
        if (lat >= 0) connStr += L"  (" + std::to_wstring(lat) + L" ms)";
        connCol = RGB(20, 150, 70);
    } else {
        connStr = L"\x25CB Waiting for tablet\u2026";
        connCol = RGB(190, 120, 20);
    }
    drawLabelValue(hdc, x, y, L"CONNECTION", connStr, connCol);

    bool videoClient; int qmode, activeLevel;
    {
        std::lock_guard<std::mutex> lk(st.mutex());
        videoClient = st.videoClientConnected;
        qmode = st.mirrorQuality;
        activeLevel = st.mirrorActiveLevel;
    }
    auto levelName = [](int l) -> const wchar_t* {
        return l == 2 ? L"Low" : l == 1 ? L"Medium" : L"High";
    };
    std::wstring modeStr;
    switch (mode) {
        case Mode::Graphics: modeStr = L"Graphics tablet (pen injection)"; break;
        case Mode::Mirror:
            modeStr = L"Mirror (desktop \x2192 tablet)";
            modeStr += videoClient ? L"  \x25CF streaming" : L"  (no video client)";
            if (videoClient) {
                if (qmode == 0) modeStr += std::wstring(L"  \x2014 Auto (") + levelName(activeLevel) + L")";
                else modeStr += std::wstring(L"  \x2014 ") + levelName(qmode - 1);
            }
            break;
        default: modeStr = L"Whiteboard / document"; break;
    }
    drawLabelValue(hdc, x, y, L"MODE", modeStr, RGB(40, 60, 120));

    std::wstring addr = proto::utf8to16(ip) + L" : " + std::to_wstring(port);
    drawLabelValue(hdc, x, y, L"THIS PC ON THE LAN", addr, RGB(30, 34, 44));

    // Pairing code (big)
    SetTextColor(hdc, RGB(110, 110, 120));
    SelectObject(hdc, g_fSmall);
    TextOutW(hdc, x, y, L"PAIRING CODE", 12);
    y += 20;
    SetTextColor(hdc, RGB(10, 60, 160));
    SelectObject(hdc, g_fCode);
    std::wstring wcode = proto::utf8to16(code);
    TextOutW(hdc, x, y, wcode.c_str(), (int)wcode.size());
    y += 54;

    // QR (encodes penbridge://ip:port?code=xxxx) at top-right.
    std::string qrText = "penbridge://" + ip + ":" + std::to_string(port) +
                         "?code=" + code;
    qr::draw(hdc, 280, 70, 170, qrText);
    SetTextColor(hdc, RGB(140, 140, 150));
    SelectObject(hdc, g_fSmall);
    TextOutW(hdc, 280, 244, L"Scan with the PenBridge app", 27);

    // Combo labels (combos themselves are child controls placed in WM_CREATE).
    SetTextColor(hdc, RGB(120, 120, 130));
    SelectObject(hdc, g_fSmall);
    TextOutW(hdc, x, 300, L"GRAPHICS-MODE TARGET MONITOR", 28);
    TextOutW(hdc, x, 354, L"MIRROR-MODE MONITOR TO SHARE", 28);
    TextOutW(hdc, x, 408, L"MIRROR QUALITY / RESOLUTION", 27);

    EndPaint(hwnd, &ps);
}

static LRESULT WndProcImpl(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            g_fTitle = makeFont(40, FW_BOLD);
            g_fCode = makeFont(44, FW_BOLD);
            g_fNorm = makeFont(21, FW_NORMAL);
            g_fSmall = makeFont(15, FW_NORMAL);

            HINSTANCE hInst = ((LPCREATESTRUCT)lp)->hInstance;
            HWND combo = CreateWindowExW(0, L"COMBOBOX", nullptr,
                WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                24, 320, 430, 200, hwnd, (HMENU)IDC_MONITOR, hInst, nullptr);
            SendMessageW(combo, WM_SETFONT, (WPARAM)g_fSmall, TRUE);
            populateMonitorCombo(combo, false);

            HWND mcombo = CreateWindowExW(0, L"COMBOBOX", nullptr,
                WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                24, 374, 430, 200, hwnd, (HMENU)IDC_MIRRORMON, hInst, nullptr);
            SendMessageW(mcombo, WM_SETFONT, (WPARAM)g_fSmall, TRUE);
            populateMonitorCombo(mcombo, true);

            HWND qcombo = CreateWindowExW(0, L"COMBOBOX", nullptr,
                WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                24, 428, 430, 200, hwnd, (HMENU)IDC_MIRRORQ, hInst, nullptr);
            SendMessageW(qcombo, WM_SETFONT, (WPARAM)g_fSmall, TRUE);
            SendMessageW(qcombo, CB_ADDSTRING, 0, (LPARAM)L"Auto (adapts to network)");
            SendMessageW(qcombo, CB_ADDSTRING, 0, (LPARAM)L"High (native \x2264 2560px, best)");
            SendMessageW(qcombo, CB_ADDSTRING, 0, (LPARAM)L"Medium (1920px)");
            SendMessageW(qcombo, CB_ADDSTRING, 0, (LPARAM)L"Low (1280px, weak Wi-Fi)");
            {
                AppState& st = AppState::get();
                int q;
                { std::lock_guard<std::mutex> lk(st.mutex()); q = st.mirrorQuality; }
                if (q < 0 || q > 3) q = 0;
                SendMessageW(qcombo, CB_SETCURSEL, q, 0);
            }

            auto mkBtn = [&](int id, const wchar_t* text, int bx, int by, int bw) {
                HWND b = CreateWindowExW(0, L"BUTTON", text,
                    WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                    bx, by, bw, 34, hwnd, (HMENU)(INT_PTR)id, hInst, nullptr);
                SendMessageW(b, WM_SETFONT, (WPARAM)g_fSmall, TRUE);
            };
            mkBtn(IDC_SHOW,   L"Show receiver window", 24, 486, 205);
            mkBtn(IDC_FULL,   L"Fullscreen receiver",  239, 486, 215);
            mkBtn(IDC_UPDATE, L"Check for updates",     24, 528, 205);
            mkBtn(IDC_STOP,   L"Stop PenBridge",        239, 528, 215);

            SetTimer(hwnd, 1, 1000, nullptr);  // refresh latency display
            return 0;
        }

        case WM_PB_STATUS:
        case WM_PB_MODE:
        case WM_TIMER:
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_PB_AUTOUPDATE:
            updater::checkForUpdates(hwnd, true);  // silent if already current
            return 0;

        case WM_PAINT:
            paint(hwnd);
            return 0;

        case WM_COMMAND: {
            int id = LOWORD(wp);
            if (id == IDC_MONITOR && HIWORD(wp) == CBN_SELCHANGE) {
                int sel = (int)SendMessageW((HWND)lp, CB_GETCURSEL, 0, 0);
                int target = (sel <= 0) ? -1 : (sel - 1);
                AppState& st = AppState::get();
                { std::lock_guard<std::mutex> lk(st.mutex()); st.targetMonitorIndex = target; }
                config::Data d = config::load();
                d.targetMonitorIndex = target;
                config::save(d);
                return 0;
            }
            if (id == IDC_MIRRORMON && HIWORD(wp) == CBN_SELCHANGE) {
                int sel = (int)SendMessageW((HWND)lp, CB_GETCURSEL, 0, 0);
                int target = (sel <= 0) ? -1 : (sel - 1);
                AppState& st = AppState::get();
                { std::lock_guard<std::mutex> lk(st.mutex()); st.mirrorMonitorIndex = target; }
                config::Data d = config::load();
                d.mirrorMonitorIndex = target;
                config::save(d);
                return 0;
            }
            if (id == IDC_MIRRORQ && HIWORD(wp) == CBN_SELCHANGE) {
                int sel = (int)SendMessageW((HWND)lp, CB_GETCURSEL, 0, 0);
                if (sel < 0 || sel > 3) sel = 0;  // 0=Auto,1=High,2=Medium,3=Low
                AppState& st = AppState::get();
                { std::lock_guard<std::mutex> lk(st.mutex()); st.mirrorQuality = sel; }
                config::Data d = config::load();
                d.mirrorQuality = sel;
                config::save(d);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (id == IDC_SHOW) {
                HWND wb = AppState::get().hwndWhiteboard;
                if (wb) { whiteboard::show(wb, true); SetForegroundWindow(wb); }
                return 0;
            }
            if (id == IDC_FULL) {
                HWND wb = AppState::get().hwndWhiteboard;
                if (wb) { whiteboard::show(wb, true); whiteboard::toggleFullscreen(wb); }
                return 0;
            }
            if (id == IDC_UPDATE) {
                updater::checkForUpdates(hwnd, false);
                return 0;
            }
            if (id == IDC_STOP) {
                DestroyWindow(hwnd);
                return 0;
            }
            return 0;
        }

        case WM_DESTROY:
            KillTimer(hwnd, 1);
            if (g_fTitle) DeleteObject(g_fTitle);
            if (g_fCode) DeleteObject(g_fCode);
            if (g_fNorm) DeleteObject(g_fNorm);
            if (g_fSmall) DeleteObject(g_fSmall);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Guard: no C++ exception may escape a window procedure (that crashes the
// process with STATUS_FATAL_USER_CALLBACK_EXCEPTION, 0xC000041D).
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    try {
        return WndProcImpl(hwnd, msg, wp, lp);
    } catch (const std::exception& e) {
        logp::line((std::string("StatusWindow WndProc exception: ") + e.what()).c_str());
    } catch (...) {
        logp::line(L"StatusWindow WndProc unknown exception");
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool registerClass(HINSTANCE hInst) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = kClass;
    return RegisterClassExW(&wc) != 0;
}

HWND create(HINSTANCE hInst) {
    RECT r{0, 0, 480, 590};
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&r, style, FALSE);
    HWND hwnd = CreateWindowExW(0, kClass, L"PenBridge", style,
                                CW_USEDEFAULT, CW_USEDEFAULT,
                                r.right - r.left, r.bottom - r.top,
                                nullptr, nullptr, hInst, nullptr);
    if (hwnd) {
        AppState::get().hwndStatus = hwnd;
        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);
    }
    return hwnd;
}

}  // namespace statuswin
