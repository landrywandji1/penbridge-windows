#include "PenInject.h"

#include <windows.h>
#include <algorithm>
#include <mutex>

#include "Monitors.h"

namespace peninject {

static HSYNTHETICPOINTERDEVICE g_device = nullptr;
static std::mutex              g_mtx;
static std::wstring            g_err;
static bool                    g_triedDown = false;  // track contact state

bool ensureDevice() {
    std::lock_guard<std::mutex> lk(g_mtx);
    if (g_device) return true;
    g_device = CreateSyntheticPointerDevice(PT_PEN, 1, POINTER_FEEDBACK_DEFAULT);
    if (!g_device) {
        DWORD e = GetLastError();
        wchar_t buf[128];
        wsprintfW(buf, L"CreateSyntheticPointerDevice failed (err %lu)", e);
        g_err = buf;
        return false;
    }
    g_err.clear();
    return true;
}

void destroyDevice() {
    std::lock_guard<std::mutex> lk(g_mtx);
    if (g_device) {
        DestroySyntheticPointerDevice(g_device);
        g_device = nullptr;
    }
    g_triedDown = false;
}

std::wstring lastError() {
    std::lock_guard<std::mutex> lk(g_mtx);
    return g_err;
}

bool inject(Phase phase, float nx, float ny, float pressure, int tiltDeg,
            int targetMonitorIndex) {
    if (!ensureDevice()) return false;

    RECT r = monitors::targetRect(targetMonitorIndex);
    int w = r.right - r.left;
    int h = r.bottom - r.top;
    if (w <= 0 || h <= 0) return false;

    nx = std::clamp(nx, 0.0f, 1.0f);
    ny = std::clamp(ny, 0.0f, 1.0f);
    int px = r.left + (int)(nx * (w - 1));
    int py = r.top + (int)(ny * (h - 1));

    UINT32 flags = 0;
    switch (phase) {
        case Phase::Hover:
            flags = POINTER_FLAG_INRANGE | POINTER_FLAG_UPDATE;
            g_triedDown = false;
            break;
        case Phase::Down:
            flags = POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT |
                    POINTER_FLAG_DOWN;
            g_triedDown = true;
            break;
        case Phase::Move:
            flags = POINTER_FLAG_INRANGE | POINTER_FLAG_UPDATE |
                    (g_triedDown ? POINTER_FLAG_INCONTACT : 0u);
            break;
        case Phase::Up:
            flags = POINTER_FLAG_INRANGE | POINTER_FLAG_UP;
            g_triedDown = false;
            break;
    }

    POINTER_TYPE_INFO info{};
    info.type = PT_PEN;
    POINTER_PEN_INFO& pen = info.penInfo;
    pen.pointerInfo.pointerType = PT_PEN;
    pen.pointerInfo.pointerId = 1;
    pen.pointerInfo.pointerFlags = (POINTER_FLAGS)flags;
    pen.pointerInfo.ptPixelLocation.x = px;
    pen.pointerInfo.ptPixelLocation.y = py;
    pen.penMask = PEN_MASK_PRESSURE;
    int p = (int)(std::clamp(pressure, 0.0f, 1.0f) * 1024.0f);
    if (phase != Phase::Hover && p == 0) p = 1;  // in-contact needs some pressure
    pen.pressure = (UINT32)p;
    if (tiltDeg != 0) {
        pen.penMask = (PEN_MASK)(pen.penMask | PEN_MASK_TILT_X);
        pen.tiltX = std::clamp(tiltDeg, -90, 90);
    }

    std::lock_guard<std::mutex> lk(g_mtx);
    if (!g_device) return false;
    return InjectSyntheticPointerInput(g_device, &info, 1) != FALSE;
}

}  // namespace peninject
