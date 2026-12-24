#include "Protocol.h"

#include <windows.h>
#include "version.h"

namespace proto {

std::uint32_t parseColor(const std::string& hex, std::uint32_t fallback) {
    if (hex.empty() || hex[0] != '#') return fallback;
    std::string h = hex.substr(1);
    auto hexVal = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    if (h.size() == 3) {
        int r = hexVal(h[0]), g = hexVal(h[1]), b = hexVal(h[2]);
        if (r < 0 || g < 0 || b < 0) return fallback;
        return (std::uint32_t)((r * 17) << 16 | (g * 17) << 8 | (b * 17));
    }
    if (h.size() == 6) {
        std::uint32_t v = 0;
        for (char c : h) {
            int d = hexVal(c);
            if (d < 0) return fallback;
            v = (v << 4) | (std::uint32_t)d;
        }
        return v & 0xFFFFFF;
    }
    return fallback;
}

std::string welcomeLine(const std::string& pcName, const std::string& ver) {
    // Compact JSON, UTF-8. pcName is a machine name (safe chars) but keep simple.
    std::string s = "{\"t\":\"welcome\",\"pc\":\"";
    for (char c : pcName) {
        if (c == '"' || c == '\\') s += '\\';
        s += c;
    }
    s += "\",\"ver\":\"" + ver + "\"}\n";
    return s;
}

std::string denyLine(const std::string& reason) {
    return "{\"t\":\"deny\",\"reason\":\"" + reason + "\"}\n";
}

std::string pongLine(long long ts) {
    return "{\"t\":\"pong\",\"ts\":" + std::to_string(ts) + "}\n";
}

std::wstring utf8to16(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

std::string utf16to8(const std::wstring& s) {
    if (s.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0,
                                nullptr, nullptr);
    std::string a(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), &a[0], n, nullptr,
                        nullptr);
    return a;
}

}  // namespace proto
