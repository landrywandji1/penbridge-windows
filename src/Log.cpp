#include "Log.h"

#include <windows.h>
#include <mutex>

#include "Config.h"
#include "Protocol.h"

namespace logp {

static std::mutex g_mtx;

static std::wstring logPath() {
    std::wstring d = config::dir();  // creates %APPDATA%\PenBridge
    if (d.empty()) return L"";
    return d + L"\\penbridge.log";
}

static std::wstring timestamp() {
    SYSTEMTIME st; GetLocalTime(&st);
    wchar_t buf[64];
    wsprintfW(buf, L"%04d-%02d-%02d %02d:%02d:%02d.%03d",
              st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
              st.wMilliseconds);
    return buf;
}

void line(const std::wstring& s) {
    try {
        std::lock_guard<std::mutex> lk(g_mtx);
        std::wstring path = logPath();
        if (path.empty()) return;
        HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ,
                               nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return;
        std::string u = proto::utf16to8(timestamp() + L"  " + s + L"\r\n");
        DWORD written = 0;
        WriteFile(h, u.data(), (DWORD)u.size(), &written, nullptr);
        CloseHandle(h);
    } catch (...) {
        // logging must never throw
    }
}

void line(const char* s) { line(proto::utf8to16(s ? s : "")); }

void init() {
    line(L"==== PenBridge starting ====");
}

}  // namespace logp
