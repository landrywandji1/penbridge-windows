#include "Updater.h"

#include <winhttp.h>
#include <shellapi.h>

#include <string>
#include <vector>

#include "Protocol.h"
#include "version.h"
#include "nlohmann/json.hpp"

#pragma comment(lib, "winhttp.lib")

using nlohmann::json;

namespace updater {

static const wchar_t* kVersionUrl =
    L"https://github.com/landrywandji1/penbridge-windows/releases/latest/download/version.json";

// GET a URL and return the body. Returns false on any failure.
static bool httpGet(const std::wstring& url, std::string& out) {
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {0}, path[2048] = {0};
    uc.lpszHostName = host; uc.dwHostNameLength = 255;
    uc.lpszUrlPath = path; uc.dwUrlPathLength = 2047;
    if (!WinHttpCrackUrl(url.c_str(), (DWORD)url.size(), 0, &uc)) return false;

    HINTERNET sess = WinHttpOpen(L"PenBridge-Updater/1.0",
                                 WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!sess) return false;

    bool ok = false;
    HINTERNET conn = WinHttpConnect(sess, host, uc.nPort, 0);
    if (conn) {
        DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
        HINTERNET req = WinHttpOpenRequest(conn, L"GET", path, nullptr,
                                           WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (req) {
            if (WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                   WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(req, nullptr)) {
                DWORD code = 0, len = sizeof(code);
                WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE |
                                             WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &code, &len,
                                    WINHTTP_NO_HEADER_INDEX);
                if (code == 200) {
                    DWORD avail = 0;
                    do {
                        avail = 0;
                        if (!WinHttpQueryDataAvailable(req, &avail)) break;
                        if (avail == 0) break;
                        std::vector<char> b(avail);
                        DWORD read = 0;
                        if (!WinHttpReadData(req, b.data(), avail, &read)) break;
                        out.append(b.data(), read);
                    } while (avail > 0);
                    ok = true;
                }
            }
            WinHttpCloseHandle(req);
        }
        WinHttpCloseHandle(conn);
    }
    WinHttpCloseHandle(sess);
    return ok;
}

static bool downloadToFile(const std::wstring& url, const std::wstring& path) {
    std::string body;
    if (!httpGet(url, body) || body.empty()) return false;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(h, body.data(), (DWORD)body.size(), &written, nullptr);
    CloseHandle(h);
    return ok && written == body.size();
}

static std::wstring tempDir() {
    wchar_t t[MAX_PATH]; GetTempPathW(MAX_PATH, t);
    std::wstring d = std::wstring(t) + L"PenBridge_update";
    CreateDirectoryW(d.c_str(), nullptr);
    return d;
}

void checkForUpdates(HWND parent, bool silent) {
    std::string body;
    if (!httpGet(kVersionUrl, body)) {
        if (!silent)
            MessageBoxW(parent, L"Could not reach the update server.\n"
                                L"Check your internet connection and try again.",
                        L"PenBridge Update", MB_OK | MB_ICONWARNING);
        return;
    }
    int remoteCode = 0;
    std::string versionName, url, notes;
    try {
        json j = json::parse(body);
        remoteCode = j.value("versionCode", 0);
        versionName = j.value("versionName", "");
        url = j.value("url", "");
        notes = j.value("notes", "");
    } catch (...) {
        if (!silent)
            MessageBoxW(parent, L"The update information was malformed.",
                        L"PenBridge Update", MB_OK | MB_ICONWARNING);
        return;
    }

    if (remoteCode <= PENBRIDGE_VERSION_CODE) {
        if (!silent)
            MessageBoxW(parent, L"You are running the latest version of PenBridge.",
                        L"PenBridge Update", MB_OK | MB_ICONINFORMATION);
        return;
    }

    std::wstring msg = L"A new version of PenBridge is available.\n\n";
    msg += L"Installed: " + proto::utf8to16(PENBRIDGE_VERSION_NAME) + L"\n";
    msg += L"Available: " + proto::utf8to16(versionName) + L"\n";
    if (!notes.empty()) msg += L"\n" + proto::utf8to16(notes) + L"\n";
    msg += L"\nDownload and install it now?";
    if (MessageBoxW(parent, msg.c_str(), L"PenBridge Update",
                    MB_YESNO | MB_ICONQUESTION) != IDYES)
        return;
    if (url.empty()) {
        MessageBoxW(parent, L"The update did not provide a download URL.",
                    L"PenBridge Update", MB_OK | MB_ICONWARNING);
        return;
    }

    std::wstring dir = tempDir();
    std::wstring zip = dir + L"\\PenBridge.zip";
    std::wstring ext = dir + L"\\extracted";
    if (!downloadToFile(proto::utf8to16(url), zip)) {
        MessageBoxW(parent, L"Failed to download the update.",
                    L"PenBridge Update", MB_OK | MB_ICONERROR);
        return;
    }

    // Extract with PowerShell's Expand-Archive (built into Windows).
    std::wstring cmd = L"-NoProfile -ExecutionPolicy Bypass -Command "
                       L"\"Expand-Archive -LiteralPath '" + zip +
                       L"' -DestinationPath '" + ext + L"' -Force\"";
    SHELLEXECUTEINFOW sei{}; sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"open";
    sei.lpFile = L"powershell.exe";
    sei.lpParameters = cmd.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei) || !sei.hProcess) {
        MessageBoxW(parent, L"Failed to extract the update.",
                    L"PenBridge Update", MB_OK | MB_ICONERROR);
        return;
    }
    WaitForSingleObject(sei.hProcess, 60 * 1000);
    CloseHandle(sei.hProcess);

    // Find PenBridge.exe (top level or one subfolder deep).
    std::wstring newExe = ext + L"\\PenBridge.exe";
    if (GetFileAttributesW(newExe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        WIN32_FIND_DATAW fd{};
        HANDLE hf = FindFirstFileW((ext + L"\\*").c_str(), &fd);
        if (hf != INVALID_HANDLE_VALUE) {
            do {
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                    wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) {
                    std::wstring cand = ext + L"\\" + fd.cFileName + L"\\PenBridge.exe";
                    if (GetFileAttributesW(cand.c_str()) != INVALID_FILE_ATTRIBUTES) {
                        newExe = cand; break;
                    }
                }
            } while (FindNextFileW(hf, &fd));
            FindClose(hf);
        }
    }

    if (GetFileAttributesW(newExe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(parent, L"The update package did not contain PenBridge.exe.\n"
                            L"The downloaded files are in your Temp folder.",
                    L"PenBridge Update", MB_OK | MB_ICONWARNING);
        return;
    }

    // Launch the new build and exit this one. (Simple, safe self-update: the
    // user runs the freshly extracted exe; the old one quits.)
    ShellExecuteW(nullptr, L"open", newExe.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    PostQuitMessage(0);
}

}  // namespace updater
