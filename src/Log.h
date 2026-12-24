#pragma once
#include <string>

// Minimal append-only log at %APPDATA%\PenBridge\penbridge.log. Never throws.
namespace logp {

void init();                       // write a session banner
void line(const std::wstring& s);  // timestamped line
void line(const char* s);          // narrow convenience

}  // namespace logp
