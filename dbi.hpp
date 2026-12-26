#pragma once
// Reads what DBI left on the SD card: its save backup zips and their folder. Testable on a PC.
#include <dirent.h>
#include <cstdlib>
#include <cstdio>
#include <string>
#include <vector>
#include "archive.hpp"
#include "paths.hpp"

// The value of key=value in ini text, or "".
inline std::string iniValue(const std::string& text, const char* key) {
    size_t n = strlen(key);
    for (size_t at = 0; at < text.size();) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        auto trim = [](std::string s) {
            size_t a = s.find_first_not_of(" \t\r\""), b = s.find_last_not_of(" \t\r\"");
            return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
        };
        std::string name = trim(line.substr(0, eq));
        if (name.size() == n && !strncasecmp(name.c_str(), key, n)) return trim(line.substr(eq + 1));
    }
    return "";
}

// The name=value lines of one [section] of an ini file.
inline std::vector<std::pair<std::string, std::string>> iniSection(const std::string& path, const char* section) {
    std::vector<std::pair<std::string, std::string>> out;
    FILE* f = fopen(path.c_str(), "r");
    if (!f) return out;
    char line[1024];
    bool inside = false;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == '[') inside = !strncasecmp(line + 1, section, strlen(section)) && line[strlen(section) + 1] == ']';
        else if (char* eq = inside && line[0] != ';' ? strchr(line, '=') : nullptr) {
            *eq = 0;
            out.push_back({line, eq + 1});
        }
    }
    fclose(f);
    return out;
}

// A section from Shelf's own file and then from DBI's.
inline std::vector<std::pair<std::string, std::string>> configList(const char* section) {
    auto out = iniSection("sdmc:/shelf/sources.ini", section);
    for (const auto& entry : iniSection("sdmc:/switch/DBI/dbi.config", section)) out.push_back(entry);
    return out;
}

// SavesFolder from dbi.config, or DBI's default. Ends in '/'.
inline std::string dbiSavesFolder(const std::string& config = "sdmc:/switch/DBI/dbi.config") {
    std::string text;
    if (FILE* f = fopen(config.c_str(), "r")) {
        text.resize(0x4000);
        text.resize(fread(&text[0], 1, text.size(), f));
        fclose(f);
    }
    std::string dir = iniValue(text, "SavesFolder");
    if (dir.empty()) dir = "sdmc:/switch/DBI/saves/";
    if (dir.back() != '/') dir += '/';
    return dir;
}

inline void findZips(const std::string& dir, int depth, std::vector<std::string>& out) {
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        if (e->d_type == DT_DIR && depth > 1) findZips(dir + e->d_name + "/", depth - 1, out);
        else if (hasExt(e->d_name, ".zip")) out.push_back(dir + e->d_name);
    }
    closedir(d);
}

// Which title a backup zip belongs to: from the info file inside, else a 16 digit id in its path. 0 if unknown.
inline uint64_t backupTitle(const std::string& path) {
    std::string id = iniValue(readEntry(path, ".dbi_save_info.ini"), "TitleId");
    if (!id.empty()) return strtoull(id.c_str(), nullptr, 16);
    for (size_t i = 0, run = 0; i <= path.size(); i++) {
        if (i < path.size() && isxdigit((unsigned char)path[i])) { run++; continue; }
        if (run == 16 && path[i - 16] == '0' && path[i - 15] == '1') return strtoull(path.substr(i - 16, 16).c_str(), nullptr, 16);
        run = 0;
    }
    return 0;
}
