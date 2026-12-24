#include "Monitors.h"
#include <algorithm>

namespace monitors {

static BOOL CALLBACK enumProc(HMONITOR hMon, HDC, LPRECT, LPARAM lparam) {
    auto* out = reinterpret_cast<std::vector<MonitorInfo>*>(lparam);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(hMon, &mi)) {
        MonitorInfo info;
        info.rect = mi.rcMonitor;
        info.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
        int w = mi.rcMonitor.right - mi.rcMonitor.left;
        int h = mi.rcMonitor.bottom - mi.rcMonitor.top;
        wchar_t buf[128];
        wsprintfW(buf, L"Monitor %zu (%dx%d)%s", out->size() + 1, w, h,
                  info.primary ? L" \x2022 primary" : L"");
        info.name = buf;
        out->push_back(std::move(info));
    }
    return TRUE;
}

std::vector<MonitorInfo> enumerate() {
    std::vector<MonitorInfo> list;
    EnumDisplayMonitors(nullptr, nullptr, enumProc,
                        reinterpret_cast<LPARAM>(&list));
    // Order left-to-right so the picker index is stable and intuitive.
    std::sort(list.begin(), list.end(), [](const MonitorInfo& a, const MonitorInfo& b) {
        return a.rect.left < b.rect.left;
    });
    return list;
}

RECT targetRect(int index) {
    auto list = enumerate();
    if (list.empty()) {
        // Fallback: the whole virtual screen / primary metrics.
        RECT r{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        return r;
    }
    if (index >= 0 && index < (int)list.size()) return list[index].rect;
    for (const auto& m : list)
        if (m.primary) return m.rect;
    return list[0].rect;
}

}  // namespace monitors
