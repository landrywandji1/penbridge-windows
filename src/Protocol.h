#pragma once
// PenBridge wire-protocol v1 helpers (newline-delimited compact JSON).
#include <cstdint>
#include <string>

namespace proto {

// Parse "#RRGGBB" (or "#RGB") into 0xRRGGBB. Returns fallback on bad input.
std::uint32_t parseColor(const std::string& hex, std::uint32_t fallback = 0x111111);

// Build the lines the PC sends to Android. Each already ends with '\n'.
std::string welcomeLine(const std::string& pcName, const std::string& ver);
std::string denyLine(const std::string& reason);
std::string pongLine(long long ts);

// UTF-8 <-> UTF-16 helpers (Win32).
std::wstring utf8to16(const std::string& s);
std::string  utf16to8(const std::wstring& s);

}  // namespace proto
