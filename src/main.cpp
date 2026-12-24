#include <windows.h>
#include <objbase.h>
#include <commctrl.h>

#include <random>
#include <string>
#include <thread>

#include "AppState.h"
#include "Config.h"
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

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    // Seed shared state.
    config::Data cfg = config::load();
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

    if (!statuswin::registerClass(hInst) || !whiteboard::registerClass(hInst)) {
        MessageBoxW(nullptr, L"Failed to register window classes.", L"PenBridge",
                    MB_OK | MB_ICONERROR);
        return 1;
    }

    HWND status = statuswin::create(hInst);
    HWND wb = whiteboard::create(hInst);
    if (!status || !wb) {
        MessageBoxW(nullptr, L"Failed to create the application windows.",
                    L"PenBridge", MB_OK | MB_ICONERROR);
        return 1;
    }
    whiteboard::show(wb, true);     // visible so the user can place it for sharing
    SetForegroundWindow(status);

    server::start(cfg.port);          // control channel (7788)
    video::start(cfg.port + 1);       // mirror video channel (7789)

    // Kick a silent update check shortly after launch (runs on the UI thread).
    std::thread([status]() {
        Sleep(3000);
        if (IsWindow(status)) PostMessageW(status, WM_PB_AUTOUPDATE, 0, 0);
    }).detach();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    video::stop();
    server::stop();
    CoUninitialize();
    return (int)msg.wParam;
}
