#pragma once
#include <string>

// PenBridge TCP server (port 7788). Runs its socket loop on a background thread
// and marshals parsed messages to the UI thread via PostMessage.
namespace server {

// Start the background thread listening on `port`. Safe to call once.
bool start(int port);

// Signal the thread to stop and join it.
void stop();

// Current LAN IPv4 (best guess), "0.0.0.0" if none found.
std::string lanIPv4();

}  // namespace server
