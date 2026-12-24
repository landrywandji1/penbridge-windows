#pragma once
#include <windows.h>
#include <vector>
#include "AppState.h"

namespace monitors {

// Enumerate all display monitors (left-to-right order).
std::vector<MonitorInfo> enumerate();

// Rect of the chosen target monitor for graphics-tablet injection.
// index < 0 or out of range => primary monitor.
RECT targetRect(int index);

}  // namespace monitors
