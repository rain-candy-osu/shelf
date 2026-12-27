#pragma once
// Which release is newer, and whether a download is a whole NRO. Testable on a PC.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static const char RELEASES[] = "https://github.com/rain-candy-osu/shelf/releases";

// "0.41" from the address of a release, or "" when it is anything but a plain version.
inline std::string releaseVersion(const std::string& url) {
    std::string start = std::string(RELEASES) + "/tag/v";
    if (url.compare(0, start.size(), start)) return "";
    std::string version = url.substr(start.size());
    return version.size() > 12 || version.find_first_not_of("0123456789.") != std::string::npos ? "" : version;
}

// Part by part, so 0.40 is newer than 0.4 and 0.100 newer than 0.99.
inline bool newerVersion(const std::string& a, const std::string& b) {
    const char *x = a.c_str(), *y = b.c_str();
    while (*x || *y) {
        char *endX, *endY;
        long left = strtol(x, &endX, 10), right = strtol(y, &endY, 10);
        if (left != right) return left > right;
        x = endX + (*endX != 0), y = endY + (*endY != 0);
    }
    return false;
}

inline bool wholeNro(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    char head[0x20];
    uint32_t size = 0;
    bool ok = fread(head, 1, sizeof head, f) == sizeof head && !memcmp(head + 0x10, "NRO0", 4) && !fseek(f, 0, SEEK_END);
    memcpy(&size, head + 0x18, 4);  // without the icon and name after it
    ok = ok && size >= sizeof head && (uint64_t)ftell(f) >= size;
    fclose(f);
    return ok;
}
