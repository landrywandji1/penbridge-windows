#include "AppState.h"
#include <algorithm>
#include <iterator>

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
