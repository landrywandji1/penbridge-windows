#pragma once
#include <windows.h>
#include <string>

namespace qr {

// Draw a QR code encoding `text` into the square region starting at (x,y) with
// the given pixel size, using GDI on hdc. Draws nothing on failure (QR is a
// nice-to-have). Returns the actual drawn size in pixels (0 on failure).
int draw(HDC hdc, int x, int y, int sizePx, const std::string& text);

}  // namespace qr
