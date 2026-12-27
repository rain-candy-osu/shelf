#pragma once
// Names of titles that are not installed, from blawar's titledb. Testable on a PC.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <string>

// The text of a JSON string, from just after its opening quote.
inline std::string jsonText(const char* p) {
    std::string out;
    auto unit = [](const char* hex) { return (uint32_t)strtoul(std::string(hex, strnlen(hex, 4)).c_str(), nullptr, 16); };
    for (; *p && *p != '"'; p++) {
        if (*p != '\\') { out += *p; continue; }
        if (!*++p) break;
        if (*p != 'u') { out += strchr("nrtbf", *p) ? ' ' : *p; continue; }
        if (strnlen(p, 5) < 5) break;
        uint32_t c = unit(p + 1);
        p += 4;
        if (c >> 10 == 0x36 && p[1] == '\\' && p[2] == 'u' && strnlen(p, 7) == 7)
            c = 0x10000 + ((c & 0x3FF) << 10) + (unit(p + 3) & 0x3FF), p += 6;
        if (c < 0x80) out += c < ' ' ? ' ' : (char)c;
        else {
            if (c < 0x800) out += (char)(0xC0 | c >> 6);
            else {
                if (c < 0x10000) out += (char)(0xE0 | c >> 12);
                else out += (char)(0xF0 | c >> 18), out += (char)(0x80 | (c >> 12 & 63));
                out += (char)(0x80 | (c >> 6 & 63));
            }
            out += (char)(0x80 | (c & 63));
        }
    }
    return out;
}

// Picks "id" and "name" out of the 100 MB file as it arrives, by its fixed layout: one key per line, id before name.
// shortcut: a file that is not indented like titledb's finds nothing, use a JSON parser if they ever change it.
struct TitleScanner {
    std::function<void(uint64_t, const std::string&)> found;
    std::string line;
    uint64_t id = 0;

    void feed(const char* p, size_t n) {
        for (; n; p++, n--) {
            if (*p != '\n') { line += *p; continue; }
            if (line.rfind("    \"", 0) == 0) id = 0;  // the next title starts
            else if (line.rfind("        \"id\": \"", 0) == 0) id = strtoull(line.c_str() + 15, nullptr, 16);
            else if (id && line.rfind("        \"name\": \"", 0) == 0) found(id, jsonText(line.c_str() + 17));
            line.clear();
        }
    }
};

static const char TITLES_FILE[] = "sdmc:/shelf/titles.txt";  // id|name lines

inline std::map<uint64_t, std::string> readTitles(const char* path) {
    std::map<uint64_t, std::string> out;
    FILE* f = fopen(path, "r");
    if (!f) return out;
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (char* bar = strchr(line, '|')) out[strtoull(line, nullptr, 16)] = bar + 1;
    }
    fclose(f);
    return out;
}
