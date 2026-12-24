#include "Qr.h"

#include "qrcodegen.hpp"

namespace qr {

int draw(HDC hdc, int x, int y, int sizePx, const std::string& text) {
    using qrcodegen::QrCode;
    try {
        QrCode code = QrCode::encodeText(text.c_str(), QrCode::Ecc::MEDIUM);
        int n = code.getSize();
        if (n <= 0) return 0;

        const int quiet = 2;                       // quiet-zone modules
        int total = n + quiet * 2;
        int scale = sizePx / total;
        if (scale < 1) scale = 1;
        int drawn = total * scale;

        // White background.
        HBRUSH white = (HBRUSH)GetStockObject(WHITE_BRUSH);
        RECT bg{x, y, x + drawn, y + drawn};
        FillRect(hdc, &bg, white);

        HBRUSH black = (HBRUSH)GetStockObject(BLACK_BRUSH);
        for (int my = 0; my < n; ++my) {
            for (int mx = 0; mx < n; ++mx) {
                if (code.getModule(mx, my)) {
                    RECT cell{
                        x + (mx + quiet) * scale,
                        y + (my + quiet) * scale,
                        x + (mx + quiet + 1) * scale,
                        y + (my + quiet + 1) * scale};
                    FillRect(hdc, &cell, black);
                }
            }
        }
        return drawn;
    } catch (...) {
        return 0;  // too-long text or any error: skip silently
    }
}

}  // namespace qr
