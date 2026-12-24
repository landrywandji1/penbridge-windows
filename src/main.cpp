#include <windows.h>
#include <objbase.h>
#include <commctrl.h>

#include <exception>
#include <random>
#include <string>
#include <thread>

#include "AppState.h"
#include "Config.h"
#include "Log.h"
#include "Protocol.h"
#include "Server.h"
#include "StatusWindow.h"
#include "Video.h"
#include "Whiteboard.h"
#include "version.h"

#pragma comment(lib, "comctl32.lib")

static std::string makePairingCode() {
    std::random_device rd;
    std::mt19937 gen(rd() ^ (unsigned)GetTickCount64());
    std::uniform_int_distribution<int> dist(0, 999999);
    char buf[8];
    wsprintfA(buf, "%06d", dist(gen));
    return std::string(buf);
}

static std::string computerName() {
    wchar_t name[MAX_COMPUTERNAME_LENGTH + 1] = {0};
    DWORD n = MAX_COMPUTERNAME_LENGTH + 1;
    if (GetComputerNameW(name, &n)) return proto::utf16to8(name);
    return "PC";
}

static int runApp(HINSTANCE hInst) {
    // COM must be initialized before any WIC / Direct2D imaging use.
    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    logp::line(L"CoInitializeEx done");
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    // Seed shared state. Config parsing tolerates a missing/garbage file.
    config::Data cfg;
    try { cfg = config::load(); }
    catch (...) { logp::line(L"config::load threw; using defaults"); cfg = config::Data{}; }
    {
        AppState& st = AppState::get();
        std::lock_guard<std::mutex> lk(st.mutex());
        st.pairingCode = makePairingCode();
        st.pcName = computerName();
        st.port = cfg.port;
        st.targetMonitorIndex = cfg.targetMonitorIndex;
        st.mirrorMonitorIndex = cfg.mirrorMonitorIndex;
        st.lanIp = server::lanIPv4();
    }
    logp::line(L"state seeded");

    if (!statuswin::registerClass(hInst) || !whiteboard::registerClass(hInst)) {
        logp::line(L"RegisterClass failed");
        MessageBoxW(nullptr, L"Failed to register window classes.", L"PenBridge",
                    MB_OK | MB_ICONERROR);
        return 1;
    }

    HWND status = statuswin::create(hInst);
    logp::line(status ? L"status window created" : L"status window FAILED");
    HWND wb = whiteboard::create(hInst);
    logp::line(wb ? L"whiteboard window created" : L"whiteboard window FAILED");
    if (!status || !wb) {
        MessageBoxW(nullptr, L"Failed to create the application windows.",
                    L"PenBridge", MB_OK | MB_ICONERROR);
        return 1;
    }
    whiteboard::show(wb, true);     // visible so the user can place it for sharing
    SetForegroundWindow(status);

    server::start(cfg.port);          // control channel (7788)
    video::start(cfg.port + 1);       // mirror video channel (7789)
    logp::line(L"servers started; entering message loop");

    // Kick a silent update check shortly after launch (runs on the UI thread).
    std::thread([status]() {
        Sleep(3000);
        if (IsWindow(status)) PostMessageW(status, WM_PB_AUTOUPDATE, 0, 0);
    }).detach();

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    video::stop();
    server::stop();
    if (SUCCEEDED(hrCo)) CoUninitialize();
    logp::line(L"clean exit");
    return (int)msg.wParam;
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    logp::init();
    try {
        return runApp(hInst);
    } catch (const std::exception& e) {
        logp::line((std::string("FATAL: ") + e.what()).c_str());
        MessageBoxA(nullptr, e.what(), "PenBridge - fatal error", MB_OK | MB_ICONERROR);
        return 2;
    } catch (...) {
        logp::line(L"FATAL: unknown exception at top level");
        MessageBoxW(nullptr, L"PenBridge hit a fatal error at startup.\n"
                            L"See %APPDATA%\\PenBridge\\penbridge.log for details.",
                    L"PenBridge - fatal error", MB_OK | MB_ICONERROR);
        return 2;
    }
}
