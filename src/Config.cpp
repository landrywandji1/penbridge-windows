#include "Config.h"

#include <shlobj.h>
#include <fstream>
#include <map>
#include <sstream>
#include <string>

#include "Protocol.h"  // utf16to8 / utf8to16

namespace config {

std::wstring dir() {
    PWSTR path = nullptr;
    std::wstring result;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &path))) {
        result = path;
        result += L"\\PenBridge";
        CreateDirectoryW(result.c_str(), nullptr);
    }
    if (path) CoTaskMemFree(path);
    return result;
}

std::wstring filePath() {
    std::wstring d = dir();
    if (d.empty()) return L"";
    return d + L"\\config.ini";
}

Data load() {
    Data d;
    std::wstring fp = filePath();
    if (fp.empty()) return d;

    std::ifstream in(fp);  // narrow stream over an ASCII ini is fine here
    if (!in) return d;

    std::map<std::string, std::string> kv;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq);
        std::string v = line.substr(eq + 1);
        // trim trailing CR
        while (!v.empty() && (v.back() == '\r' || v.back() == '\n')) v.pop_back();
        kv[k] = v;
    }
    auto geti = [&](const char* k, int def) {
        auto it = kv.find(k);
        if (it == kv.end()) return def;
        try { return std::stoi(it->second); } catch (...) { return def; }
    };
    d.port = geti("port", d.port);
    d.targetMonitorIndex = geti("targetMonitor", d.targetMonitorIndex);
    d.mirrorMonitorIndex = geti("mirrorMonitor", d.mirrorMonitorIndex);
    d.mirrorQuality = geti("mirrorQuality", d.mirrorQuality);
    d.wbX = geti("wbX", d.wbX);
    d.wbY = geti("wbY", d.wbY);
    d.wbW = geti("wbW", d.wbW);
    d.wbH = geti("wbH", d.wbH);
    d.wbFullscreen = geti("wbFullscreen", 0) != 0;
    d.startWithWindows = geti("startWithWindows", 0) != 0;
    return d;
}

void save(const Data& d) {
    std::wstring fp = filePath();
    if (fp.empty()) return;
    std::ofstream out(fp, std::ios::trunc);
    if (!out) return;
    out << "# PenBridge configuration\n";
    out << "port=" << d.port << "\n";
    out << "targetMonitor=" << d.targetMonitorIndex << "\n";
    out << "mirrorMonitor=" << d.mirrorMonitorIndex << "\n";
    out << "mirrorQuality=" << d.mirrorQuality << "\n";
    out << "wbX=" << d.wbX << "\n";
    out << "wbY=" << d.wbY << "\n";
    out << "wbW=" << d.wbW << "\n";
    out << "wbH=" << d.wbH << "\n";
    out << "wbFullscreen=" << (d.wbFullscreen ? 1 : 0) << "\n";
    out << "startWithWindows=" << (d.startWithWindows ? 1 : 0) << "\n";
}

}  // namespace config
