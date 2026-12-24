#pragma once
#include <windows.h>
#include <string>

// Tiny key=value config stored at %APPDATA%\PenBridge\config.ini.
namespace config {

struct Data {
    int  port = 7788;
    int  targetMonitorIndex = -1;   // -1 => primary (graphics mode)
    int  mirrorMonitorIndex = -1;   // -1 => primary (mirror mode)
    int  mirrorQuality = 0;         // 0=Auto, 1=High, 2=Medium, 3=Low
    // Whiteboard window placement (virtual-screen coords). -1 => unset/center.
    int  wbX = -1, wbY = -1, wbW = 1000, wbH = 700;
    bool wbFullscreen = false;
    bool startWithWindows = false;
};

std::wstring dir();        // %APPDATA%\PenBridge (created if missing)
std::wstring filePath();   // ...\config.ini

Data load();
void save(const Data& d);

}  // namespace config
