#pragma once
// Shared application state, accessed from the Winsock server thread and the UI
// thread. Everything behind AppState::mutex().
#include <windows.h>
#include <array>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

// Custom window messages (UI thread) posted from the server thread.
#define WM_PB_STATUS     (WM_APP + 1)  // connection / latency / mode changed
#define WM_PB_WB_DIRTY   (WM_APP + 2)  // whiteboard strokes changed -> repaint
#define WM_PB_MODE       (WM_APP + 3)  // mode changed -> show/hide whiteboard
#define WM_PB_AUTOUPDATE (WM_APP + 9)  // kick a silent update check (UI thread)

enum class Mode { Whiteboard = 0, Graphics = 1, Mirror = 2 };
enum class Tool { Pen = 0, Marker = 1, Highlighter = 2, Eraser = 3 };

struct Stroke {
    long long       id = 0;
    int             page = 0;
    Tool            tool = Tool::Pen;
    std::uint32_t   rgb = 0x111111;              // 0xRRGGBB
    std::vector<std::array<float, 3>> pts;        // normalized {x, y, pressure}
};

// A cached document page image (raw JPEG bytes decoded lazily by the render
// thread into a Direct2D bitmap). stamp changes whenever the bytes change.
struct DocPage {
    std::vector<std::uint8_t> jpeg;
    int           w = 0, h = 0;        // page pixel dimensions (for aspect)
    std::uint64_t stamp = 0;
};

// Monitor rectangle + name, filled by Monitors::enumerate().
struct MonitorInfo {
    RECT    rect{};        // virtual-screen coords
    bool    primary = false;
    std::wstring name;     // e.g. "Monitor 1 (1920x1080)"
};

class AppState {
public:
    static AppState& get();

    std::mutex& mutex() { return mtx_; }

    // --- Pairing / identity (set once at launch) ---
    std::string pairingCode;      // 6 digits
    std::string pcName;           // GetComputerName (UTF-8)
    std::string lanIp = "0.0.0.0";
    int         port = 7788;

    // --- Live connection status ---
    bool        connected = false;
    std::string deviceName;       // Android model
    std::string clientVer;
    int         latencyMs = -1;

    // --- Mode ---
    Mode        mode = Mode::Whiteboard;

    // --- Whiteboard content ---
    std::vector<Stroke> strokes;
    int         currentPage = 0;
    bool        laserOn = false;
    float       laserX = 0.f, laserY = 0.f;

    // Active eraser stroke (streamed like any stroke but erases instead of inks).
    bool        eraserActive = false;
    long long   eraserId = 0;
    long long   nextEraseId = -1;   // negative ids for erase-split fragments

    // --- Document mode (PDF / image page bitmaps streamed from the tablet) ---
    bool          docMode = false;
    std::string   docName;
    int           docPages = 0;
    std::map<int, DocPage> docPageCache;   // page index -> image bytes
    std::uint64_t docStampSeq = 0;         // bumped per doc_page to version it

    // --- Graphics-tablet mode settings ---
    int         targetMonitorIndex = -1;  // -1 => primary; otherwise index

    // --- Mirror mode settings ---
    int         mirrorMonitorIndex = -1;  // which monitor to mirror/inject onto
    int         mirrorQuality = 0;        // 0=Auto, 1=High, 2=Medium, 3=Low
    int         mirrorActiveLevel = 0;    // live level in use: 0=High,1=Medium,2=Low
    bool        videoClientConnected = false;

    // --- Window handles (set by UI thread) ---
    HWND        hwndStatus = nullptr;
    HWND        hwndWhiteboard = nullptr;

    // Stroke helpers (call with mutex held).
    Stroke* findStroke(long long id);
    void    undoLast();
    void    clearPage(int page);
    // Erase ink within radius r (normalized) of (x,y) on `page`, splitting any
    // stroke the eraser passes through. Never touches eraser strokes or the page
    // image (images are a separate layer).
    void    eraseAt(float x, float y, float r, int page);

private:
    AppState() = default;
    std::mutex mtx_;
};
