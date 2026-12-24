#include "AppState.h"
#include <algorithm>
#include <iterator>
#include <utility>

AppState& AppState::get() {
    static AppState instance;
    return instance;
}

Stroke* AppState::findStroke(long long id) {
    // Active stroke is near the end; scan backwards.
    for (auto it = strokes.rbegin(); it != strokes.rend(); ++it) {
        if (it->id == id) return &(*it);
    }
    return nullptr;
}

void AppState::undoLast() {
    // Remove the most recent stroke on the current page.
    for (auto it = strokes.rbegin(); it != strokes.rend(); ++it) {
        if (it->page == currentPage) {
            strokes.erase(std::next(it).base());
            return;
        }
    }
}

void AppState::clearPage(int page) {
    strokes.erase(
        std::remove_if(strokes.begin(), strokes.end(),
                       [page](const Stroke& s) { return s.page == page; }),
        strokes.end());
}

void AppState::eraseAt(float x, float y, float r, int page) {
    const float r2 = r * r;
    std::vector<Stroke> out;
    out.reserve(strokes.size() + 4);

    for (auto& s : strokes) {
        if (s.page != page || s.tool == Tool::Eraser || s.pts.empty()) {
            out.push_back(std::move(s));
            continue;
        }
        // Does the eraser touch this stroke at all?
        bool hit = false;
        for (const auto& p : s.pts) {
            float dx = p[0] - x, dy = p[1] - y;
            if (dx * dx + dy * dy <= r2) { hit = true; break; }
        }
        if (!hit) { out.push_back(std::move(s)); continue; }

        // Split the stroke into runs of points that survive the eraser.
        std::vector<std::array<float, 3>> run;
        auto flush = [&]() {
            if (!run.empty()) {
                Stroke ns;
                ns.id = nextEraseId--;   // unique negative id (never matches input)
                ns.page = s.page;
                ns.tool = s.tool;
                ns.rgb = s.rgb;
                ns.pts = std::move(run);
                out.push_back(std::move(ns));
                run.clear();
            }
        };
        for (const auto& p : s.pts) {
            float dx = p[0] - x, dy = p[1] - y;
            if (dx * dx + dy * dy <= r2) flush();   // point erased -> break the run
            else run.push_back(p);
        }
        flush();
    }
    strokes.swap(out);
}
