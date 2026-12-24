#pragma once
#include <windows.h>

namespace updater {

// Check GitHub Releases for a newer version.json. If `silent`, show nothing when
// already up to date (used for an automatic check); otherwise report either way.
// Must be called from the UI thread (shows message boxes).
void checkForUpdates(HWND parent, bool silent);

}  // namespace updater
