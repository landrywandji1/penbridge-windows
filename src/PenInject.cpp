#include "PenInject.h"

#include <windows.h>
#include <algorithm>
#include <mutex>

#include "Log.h"
#include "Monitors.h"

namespace peninject {

static HSYNTHETICPOINTERDEVICE g_device = nullptr;
static std::mutex              g_mtx;
static std::wstring            g_err;
static bool                    g_triedDown = false;  // track contact state
static bool                    g_inRange = false;    // pen currently in range

bool ensureDevice() {
    std::lock_guard<std::mutex> lk(g_mtx);
    if (g_device) return true;
    g_device = CreateSyntheticPointerDevice(PT_PEN, 1, POINTER_FEEDBACK_DEFAULT);
    if (!g_device) {
        DWORD e = GetLastError();
        wchar_t buf[128];
        wsprintfW(buf, L"CreateSyntheticPointerDevice FAILED (err %lu)", e);
        g_err = buf;
        logp::line(buf);
        return false;
    }
    g_err.clear();
    logp::line(L"CreateSyntheticPointerDevice OK (PT_PEN)");
    return true;
}

void destroyDevice() {
    std::lock_guard<std::mutex> lk(g_mtx);
    if (g_device) {
        DestroySyntheticPointerDevice(g_device);
        g_device = nullptr;
    }
    g_triedDown = false;
    g_inRange = false;
}

std::wstring lastError() {
    std::lock_guard<std::mutex> lk(g_mtx);
    return g_err;
}

// Build and inject one pen frame. Must be called with g_mtx held.
static bool injectFrame(UINT32 flags, int px, int py, int pressure1024,
                        int tiltDeg) {
    if (!g_device) return false;
    POINTER_TYPE_INFO info{};
    info.type = PT_PEN;
    POINTER_PEN_INFO& pen = info.penInfo;
    pen.pointerInfo.pointerType = PT_PEN;
    pen.pointerInfo.pointerId = 1;
    pen.pointerInfo.pointerFlags = (POINTER_FLAGS)flags;
    pen.pointerInfo.ptPixelLocation.x = px;
    pen.pointerInfo.ptPixelLocation.y = py;
    pen.penMask = PEN_MASK_PRESSURE;
    pen.pressure = (UINT32)std::clamp(pressure1024, 0, 1024);
    if (tiltDeg != 0) {
        pen.penMask = (PEN_MASK)(pen.penMask | PEN_MASK_TILT_X);
        pen.tiltX = std::clamp(tiltDeg, -90, 90);
    }
    return InjectSyntheticPointerInput(g_device, &info, 1) != FALSE;
}

bool inject(Phase phase, float nx, float ny, float pressure, int tiltDeg,
            int targetMonitorIndex) {
    return injectRect(phase, nx, ny, pressure, tiltDeg,
                      monitors::targetRect(targetMonitorIndex));
}

bool injectRect(Phase phase, float nx, float ny, float pressure, int tiltDeg,
                const RECT& r) {
    if (!ensureDevice()) return false;

    int w = r.right - r.left;
    int h = r.bottom - r.top;
    if (w <= 0 || h <= 0) {
        logp::line(L"peninject: target monitor rect empty");
        return false;
    }

    nx = std::clamp(nx, 0.0f, 1.0f);
    ny = std::clamp(ny, 0.0f, 1.0f);
    int px = r.left + (int)(nx * (w - 1));   // absolute virtual-screen pixels
    int py = r.top + (int)(ny * (h - 1));    // clamped to the monitor rect

    int p1024 = (int)(std::clamp(pressure, 0.0f, 1.0f) * 1024.0f);

    std::lock_guard<std::mutex> lk(g_mtx);
    bool ok = true;

    switch (phase) {
        case Phase::Hover:
            ok = injectFrame(POINTER_FLAG_INRANGE | POINTER_FLAG_UPDATE,
                             px, py, 0, tiltDeg);
            g_triedDown = false; g_inRange = true;
            break;
        case Phase::Down:
            // Some digitizer stacks want an in-range (hover) frame before the
            // first contact, or the DOWN is dropped and the app never draws.
            if (!g_inRange) {
                injectFrame(POINTER_FLAG_INRANGE | POINTER_FLAG_UPDATE,
                            px, py, 0, tiltDeg);
                g_inRange = true;
            }
            if (p1024 == 0) p1024 = 1;  // in contact needs non-zero pressure
            ok = injectFrame(POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT |
                                 POINTER_FLAG_DOWN,
                             px, py, p1024, tiltDeg);
            g_triedDown = true;
            break;
        case Phase::Move:
            if (g_triedDown) {
                if (p1024 == 0) p1024 = 1;
                ok = injectFrame(POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT |
                                     POINTER_FLAG_UPDATE,
                                 px, py, p1024, tiltDeg);
            } else {
                ok = injectFrame(POINTER_FLAG_INRANGE | POINTER_FLAG_UPDATE,
                                 px, py, 0, tiltDeg);
                g_inRange = true;
            }
            break;
        case Phase::Up:
            ok = injectFrame(POINTER_FLAG_INRANGE | POINTER_FLAG_UP,
                             px, py, 0, tiltDeg);
            g_triedDown = false;
            break;
    }

    DWORD err = ok ? 0 : GetLastError();
    // Log down/up/hover always; sample moves to keep the log readable.
    static int moveLog = 0;
    bool logThis = (phase != Phase::Move) || (((moveLog++) % 15) == 0);
    if (logThis) {
        const wchar_t* ph = phase == Phase::Hover ? L"hover"
                          : phase == Phase::Down  ? L"down"
                          : phase == Phase::Up    ? L"up" : L"move";
        wchar_t buf[220];
        wsprintfW(buf,
                  L"peninject phase=%s rect=(%d,%d %dx%d) absX=%d absY=%d pr=%d ok=%d err=%lu",
                  ph, r.left, r.top, w, h, px, py, p1024, ok ? 1 : 0, err);
        logp::line(buf);
    }
    return ok;
}

}  // namespace peninject
