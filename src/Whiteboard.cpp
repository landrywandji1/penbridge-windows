#include "Whiteboard.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstring>
#include <exception>
#include <map>
#include <string>
#include <vector>

#include "AppState.h"
#include "Config.h"
#include "Log.h"
#include "Protocol.h"

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "windowscodecs.lib")

using Microsoft::WRL::ComPtr;

namespace whiteboard {

static const wchar_t* kClass = L"PenBridgeWhiteboard";

// Direct2D / DirectWrite / WIC device resources.
static ComPtr<ID2D1Factory>          g_d2d;
static ComPtr<IDWriteFactory>        g_dwrite;
static ComPtr<IWICImagingFactory>    g_wic;
static ComPtr<ID2D1HwndRenderTarget> g_rt;
static ComPtr<IDWriteTextFormat>     g_badgeFmt;
static ComPtr<ID2D1StrokeStyle>      g_round;

// Cached page bitmaps: page -> (bitmap, stamp it was decoded from).
struct CachedBmp { ComPtr<ID2D1Bitmap> bmp; std::uint64_t stamp = 0; int w = 0, h = 0; };
static std::map<int, CachedBmp> g_bmpCache;

// Fullscreen bookkeeping.
static bool  g_fullscreen = false;
static RECT  g_savedRect{};
static DWORD g_savedStyle = 0;

// UI hit rects (client coords), recomputed each paint.
static D2D1_RECT_F g_clearBtn{};

// ---------------------------------------------------------------------------

static void createDeviceIndependent() {
    if (!g_d2d) {
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, g_d2d.GetAddressOf());
    }
    if (!g_dwrite) {
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(g_dwrite.GetAddressOf()));
    }
    if (!g_wic) {
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(g_wic.GetAddressOf()));
    }
    if (!g_badgeFmt && g_dwrite) {
        g_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                   DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                   15.0f, L"en-us", g_badgeFmt.GetAddressOf());
    }
    if (!g_round && g_d2d) {
        D2D1_STROKE_STYLE_PROPERTIES p = D2D1::StrokeStyleProperties();
        p.startCap = D2D1_CAP_STYLE_ROUND;
        p.endCap = D2D1_CAP_STYLE_ROUND;
        p.lineJoin = D2D1_LINE_JOIN_ROUND;
        g_d2d->CreateStrokeStyle(p, nullptr, 0, g_round.GetAddressOf());
    }
}

static bool createRenderTarget(HWND hwnd) {
    if (g_rt) return true;
    createDeviceIndependent();
    if (!g_d2d) return false;
    RECT rc; GetClientRect(hwnd, &rc);
    D2D1_SIZE_U size = D2D1::SizeU(std::max<LONG>(rc.right - rc.left, 1),
                                   std::max<LONG>(rc.bottom - rc.top, 1));
    HRESULT hr = g_d2d->CreateHwndRenderTarget(
        D2D1::RenderTargetProperties(),
        D2D1::HwndRenderTargetProperties(hwnd, size),
        g_rt.GetAddressOf());
    return SUCCEEDED(hr);
}

static void discardDeviceResources() {
    g_rt.Reset();
    g_bmpCache.clear();  // bitmaps belong to the render target
}

// Decode cached JPEG bytes for `page` into a D2D bitmap (if needed).
static ID2D1Bitmap* bitmapForPage(int page, int& outW, int& outH) {
    AppState& st = AppState::get();
    std::vector<std::uint8_t> bytes;
    std::uint64_t stamp = 0;
    int iw = 0, ih = 0;
    {
        std::lock_guard<std::mutex> lk(st.mutex());
        auto it = st.docPageCache.find(page);
        if (it == st.docPageCache.end()) return nullptr;
        bytes = it->second.jpeg;
        stamp = it->second.stamp;
        iw = it->second.w; ih = it->second.h;
    }
    if (bytes.empty()) return nullptr;

    auto cached = g_bmpCache.find(page);
    if (cached != g_bmpCache.end() && cached->second.stamp == stamp && cached->second.bmp) {
        outW = cached->second.w; outH = cached->second.h;
        return cached->second.bmp.Get();
    }

    if (!g_wic || !g_rt) return nullptr;
    ComPtr<IWICStream> stream;
    if (FAILED(g_wic->CreateStream(stream.GetAddressOf()))) return nullptr;
    if (FAILED(stream->InitializeFromMemory(bytes.data(), (DWORD)bytes.size())))
        return nullptr;
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(g_wic->CreateDecoderFromStream(stream.Get(), nullptr,
            WICDecodeMetadataCacheOnLoad, decoder.GetAddressOf())))
        return nullptr;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.GetAddressOf()))) return nullptr;
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(g_wic->CreateFormatConverter(conv.GetAddressOf()))) return nullptr;
    if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeMedianCut)))
        return nullptr;
    ComPtr<ID2D1Bitmap> bmp;
    if (FAILED(g_rt->CreateBitmapFromWicBitmap(conv.Get(), nullptr, bmp.GetAddressOf())))
        return nullptr;

    if (iw == 0 || ih == 0) {
        UINT uw = 0, uh = 0; frame->GetSize(&uw, &uh);
        iw = (int)uw; ih = (int)uh;
    }
    CachedBmp cb; cb.bmp = bmp; cb.stamp = stamp; cb.w = iw; cb.h = ih;
    g_bmpCache[page] = cb;
    outW = iw; outH = ih;
    return g_bmpCache[page].bmp.Get();
}

// Letterbox an image of aspect iw:ih inside the client rect.
static D2D1_RECT_F fitRect(float cw, float ch, int iw, int ih) {
    if (iw <= 0 || ih <= 0) return D2D1::RectF(0, 0, cw, ch);
    float ar = (float)iw / (float)ih;
    float w = cw, h = cw / ar;
    if (h > ch) { h = ch; w = ch * ar; }
    float x = (cw - w) * 0.5f;
    float y = (ch - h) * 0.5f;
    return D2D1::RectF(x, y, x + w, y + h);
}

static float toolWidth(Tool t, float pressure) {
    float base = (t == Tool::Highlighter) ? 16.f
               : (t == Tool::Marker)      ? 6.f
                                          : 2.6f;
    return base * (0.5f + std::clamp(pressure, 0.f, 1.f));
}
static float toolAlpha(Tool t) { return t == Tool::Highlighter ? 0.35f : 1.0f; }

static void paint(HWND hwnd) {
    if (!createRenderTarget(hwnd)) return;
    AppState& st = AppState::get();

    // Snapshot the state we need under lock (strokes copied for safety).
    bool docMode; int page; bool laserOn; float lx, ly; bool connected;
    std::wstring badge;
    std::vector<Stroke> strokes;
    {
        std::lock_guard<std::mutex> lk(st.mutex());
        docMode = st.docMode;
        page = st.currentPage;
        laserOn = st.laserOn; lx = st.laserX; ly = st.laserY;
        connected = st.connected;
        std::string b = connected ? ("Live from " + st.deviceName) : "Waiting for tablet\u2026";
        if (docMode && !st.docName.empty())
            b = (connected ? st.docName : b);
        badge = proto::utf8to16(b);
        for (const auto& s : st.strokes)
            if (s.page == page && s.tool != Tool::Eraser) strokes.push_back(s);
    }

    g_rt->BeginDraw();
    g_rt->SetTransform(D2D1::Matrix3x2F::Identity());

    D2D1_SIZE_F sz = g_rt->GetSize();
    float cw = sz.width, ch = sz.height;

    // Backdrop: neutral grey when letterboxing a document, else white board.
    bool haveImg = false; int iw = 0, ih = 0; ID2D1Bitmap* img = nullptr;
    if (docMode) {
        img = bitmapForPage(page, iw, ih);
        haveImg = (img != nullptr);
    }
    g_rt->Clear(docMode ? D2D1::ColorF(0.12f, 0.12f, 0.14f)
                        : D2D1::ColorF(D2D1::ColorF::White));

    D2D1_RECT_F pageRect;
    if (docMode && haveImg) {
        pageRect = fitRect(cw, ch, iw, ih);
        g_rt->DrawBitmap(img, pageRect, 1.0f,
                         D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    } else if (docMode) {
        // Image not arrived yet: show a loading placeholder box.
        pageRect = fitRect(cw, ch, 1240, 1754);  // typical A4 portrait @150dpi
        ComPtr<ID2D1SolidColorBrush> wbrush;
        g_rt->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), wbrush.GetAddressOf());
        g_rt->FillRectangle(pageRect, wbrush.Get());
        if (g_badgeFmt) {
            ComPtr<ID2D1SolidColorBrush> gbrush;
            g_rt->CreateSolidColorBrush(D2D1::ColorF(0.5f, 0.5f, 0.5f), gbrush.GetAddressOf());
            g_rt->DrawText(L"loading page\u2026", 13, g_badgeFmt.Get(), pageRect, gbrush.Get());
        }
    } else {
        pageRect = D2D1::RectF(0, 0, cw, ch);  // blank board = full client
    }

    float pw = pageRect.right - pageRect.left;
    float ph = pageRect.bottom - pageRect.top;

    // Draw strokes mapped into the page rect.
    ComPtr<ID2D1SolidColorBrush> brush;
    g_rt->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black), brush.GetAddressOf());
    for (const auto& s : strokes) {
        if (s.pts.size() < 2) {
            // Single-point dot.
            if (s.pts.size() == 1) {
                float x = pageRect.left + s.pts[0][0] * pw;
                float y = pageRect.top + s.pts[0][1] * ph;
                brush->SetColor(D2D1::ColorF(s.rgb, toolAlpha(s.tool)));
                float r = toolWidth(s.tool, s.pts[0][2]) * 0.5f;
                g_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), r, r), brush.Get());
            }
            continue;
        }
        brush->SetColor(D2D1::ColorF(s.rgb, toolAlpha(s.tool)));
        for (size_t i = 1; i < s.pts.size(); ++i) {
            const auto& a = s.pts[i - 1];
            const auto& b = s.pts[i];
            D2D1_POINT_2F pa = D2D1::Point2F(pageRect.left + a[0] * pw,
                                             pageRect.top + a[1] * ph);
            D2D1_POINT_2F pb = D2D1::Point2F(pageRect.left + b[0] * pw,
                                             pageRect.top + b[1] * ph);
            float width = toolWidth(s.tool, (a[2] + b[2]) * 0.5f);
            g_rt->DrawLine(pa, pb, brush.Get(), width, g_round.Get());
        }
    }

    // Laser pointer (red translucent dot) within the page rect.
    if (laserOn) {
        ComPtr<ID2D1SolidColorBrush> laser;
        g_rt->CreateSolidColorBrush(D2D1::ColorF(1.f, 0.1f, 0.1f, 0.75f), laser.GetAddressOf());
        float x = pageRect.left + lx * pw;
        float y = pageRect.top + ly * ph;
        g_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), 9, 9), laser.Get());
    }

    // --- Chrome: badge (top-left) and Clear button (top-right) ---
    ComPtr<ID2D1SolidColorBrush> chrome;
    g_rt->CreateSolidColorBrush(D2D1::ColorF(0.10f, 0.45f, 0.90f, 0.92f), chrome.GetAddressOf());
    ComPtr<ID2D1SolidColorBrush> wtext;
    g_rt->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), wtext.GetAddressOf());

    D2D1_RECT_F badgeRect = D2D1::RectF(10, 10, 10 + 260, 38);
    D2D1_ROUNDED_RECT br{badgeRect, 6, 6};
    // dim badge when waiting
    chrome->SetColor(connected ? D2D1::ColorF(0.10f, 0.45f, 0.90f, 0.92f)
                               : D2D1::ColorF(0.45f, 0.45f, 0.45f, 0.85f));
    g_rt->FillRoundedRectangle(br, chrome.Get());
    if (g_badgeFmt) {
        D2D1_RECT_F t = D2D1::RectF(badgeRect.left + 10, badgeRect.top + 4,
                                    badgeRect.right - 6, badgeRect.bottom);
        g_rt->DrawText(badge.c_str(), (UINT32)badge.size(), g_badgeFmt.Get(), t, wtext.Get());
    }

    g_clearBtn = D2D1::RectF(cw - 90, 10, cw - 10, 38);
    ComPtr<ID2D1SolidColorBrush> clearBg;
    g_rt->CreateSolidColorBrush(D2D1::ColorF(0.85f, 0.25f, 0.25f, 0.92f), clearBg.GetAddressOf());
    D2D1_ROUNDED_RECT cbr{g_clearBtn, 6, 6};
    g_rt->FillRoundedRectangle(cbr, clearBg.Get());
    if (g_badgeFmt) {
        D2D1_RECT_F t = D2D1::RectF(g_clearBtn.left + 16, g_clearBtn.top + 4,
                                    g_clearBtn.right, g_clearBtn.bottom);
        g_rt->DrawText(L"Clear", 5, g_badgeFmt.Get(), t, wtext.Get());
    }

    HRESULT hr = g_rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        discardDeviceResources();
        InvalidateRect(hwnd, nullptr, FALSE);
    }
}

static void savePlacement(HWND hwnd) {
    if (g_fullscreen) return;
    WINDOWPLACEMENT wp{}; wp.length = sizeof(wp);
    if (!GetWindowPlacement(hwnd, &wp)) return;
    RECT r = wp.rcNormalPosition;
    config::Data d = config::load();
    d.wbX = r.left; d.wbY = r.top;
    d.wbW = r.right - r.left; d.wbH = r.bottom - r.top;
    d.wbFullscreen = false;
    config::save(d);
}

void toggleFullscreen(HWND hwnd) {
    if (!g_fullscreen) {
        GetWindowRect(hwnd, &g_savedRect);
        g_savedStyle = (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE);
        HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{}; mi.cbSize = sizeof(mi);
        GetMonitorInfoW(mon, &mi);
        SetWindowLongPtrW(hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        g_fullscreen = true;
    } else {
        SetWindowLongPtrW(hwnd, GWL_STYLE, g_savedStyle);
        SetWindowPos(hwnd, HWND_NOTOPMOST, g_savedRect.left, g_savedRect.top,
                     g_savedRect.right - g_savedRect.left,
                     g_savedRect.bottom - g_savedRect.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        g_fullscreen = false;
        savePlacement(hwnd);
    }
    config::Data d = config::load();
    d.wbFullscreen = g_fullscreen;
    config::save(d);
}

static LRESULT WndProcImpl(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_PB_WB_DIRTY:
        case WM_PB_MODE:
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_SIZE:
            if (g_rt) {
                g_rt->Resize(D2D1::SizeU(LOWORD(lp), HIWORD(lp)));
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps; BeginPaint(hwnd, &ps);
            paint(hwnd);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;  // avoid flicker; we paint everything

        case WM_LBUTTONDOWN: {
            float x = (float)GET_X_LPARAM(lp);
            float y = (float)GET_Y_LPARAM(lp);
            if (x >= g_clearBtn.left && x <= g_clearBtn.right &&
                y >= g_clearBtn.top && y <= g_clearBtn.bottom) {
                AppState& st = AppState::get();
                {
                    std::lock_guard<std::mutex> lk(st.mutex());
                    st.clearPage(st.currentPage);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_KEYDOWN:
            if (wp == VK_F11) { toggleFullscreen(hwnd); return 0; }
            if (wp == VK_ESCAPE && g_fullscreen) { toggleFullscreen(hwnd); return 0; }
            return 0;

        case WM_EXITSIZEMOVE:
            savePlacement(hwnd);
            return 0;

        case WM_CLOSE:
            // Don't destroy the app; just hide the receiver window.
            ShowWindow(hwnd, SW_HIDE);
            return 0;

        case WM_DESTROY:
            savePlacement(hwnd);
            discardDeviceResources();
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Guard so no C++ exception escapes the window procedure (0xC000041D).
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    try {
        return WndProcImpl(hwnd, msg, wp, lp);
    } catch (const std::exception& e) {
        logp::line((std::string("Whiteboard WndProc exception: ") + e.what()).c_str());
    } catch (...) {
        logp::line(L"Whiteboard WndProc unknown exception");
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
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kClass;
    return RegisterClassExW(&wc) != 0;
}

HWND create(HINSTANCE hInst) {
    createDeviceIndependent();
    config::Data d = config::load();
    int x = d.wbX, y = d.wbY, w = d.wbW, h = d.wbH;
    if (x < 0 || y < 0) { x = CW_USEDEFAULT; y = CW_USEDEFAULT; }
    HWND hwnd = CreateWindowExW(
        0, kClass, L"PenBridge \u2014 Receiver (share this window)",
        WS_OVERLAPPEDWINDOW, x, y, w, h, nullptr, nullptr, hInst, nullptr);
    if (hwnd) {
        AppState::get().hwndWhiteboard = hwnd;
        if (d.wbFullscreen) toggleFullscreen(hwnd);
    }
    return hwnd;
}

void show(HWND hwnd, bool visible) {
    ShowWindow(hwnd, visible ? SW_SHOW : SW_HIDE);
    if (visible) InvalidateRect(hwnd, nullptr, FALSE);
}

}  // namespace whiteboard
