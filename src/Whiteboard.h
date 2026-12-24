#pragma once
#include <windows.h>

// The clean, screen-shareable receiver window. Renders (with Direct2D):
//  - blank whiteboard strokes streamed from the tablet, or
//  - a document page image (PDF/image) with strokes overlaid, aligned to the
//    letterboxed page rect.
// Multi-monitor: movable to any monitor, F11 toggles fullscreen on the current
// monitor, last placement persisted to %APPDATA%\PenBridge.
namespace whiteboard {

bool registerClass(HINSTANCE hInst);
HWND create(HINSTANCE hInst);     // top-level window, placed from config
void toggleFullscreen(HWND hwnd); // F11 on the monitor the window is on
void show(HWND hwnd, bool visible);

}  // namespace whiteboard
