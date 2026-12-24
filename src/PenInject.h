#pragma once
#include <string>

// Injects the tablet's pen as a real Windows PEN pointer (user-mode, no driver).
namespace peninject {

enum class Phase { Hover, Down, Move, Up };

// Lazily creates the synthetic pointer device. Returns false if unsupported.
bool ensureDevice();

// Map normalized (nx,ny in 0..1) onto the chosen target monitor and inject.
// pressure 0..1 -> 0..1024, tiltDeg applied to tiltX. Returns false on failure.
bool inject(Phase phase, float nx, float ny, float pressure, int tiltDeg,
            int targetMonitorIndex);

// Release the device (on mode change / exit).
void destroyDevice();

// Human-readable reason the last ensureDevice() failed (for the UI/About).
std::wstring lastError();

}  // namespace peninject
