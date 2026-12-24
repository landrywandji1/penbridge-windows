#pragma once

// Mirror-mode video channel: a second TCP server (port 7789) that streams the
// selected monitor's desktop as MJPEG to the connected Android client.
// Frame wire format: [uint32 big-endian length][jpeg bytes], repeated while the
// control channel is in "mirror" mode.
//
// Capture uses GDI StretchBlt (chosen for guaranteed clean CI compilation).
// A DXGI Desktop Duplication path would lower latency/CPU and is noted as a
// future optimization; MJPEG is the v1 target (no H.264/Media Foundation).
namespace video {

bool start(int port);
void stop();

}  // namespace video
