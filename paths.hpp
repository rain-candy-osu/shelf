#pragma once
#include <cstdio>
#include <strings.h>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

// Directory paths always end in '/'.
inline std::string parentDir(const std::string& dir, const std::string& root) {
    if (dir == root) return root;
    return dir.substr(0, dir.rfind('/', dir.size() - 2) + 1);
}

inline std::string formatSize(long long bytes) {
    const char* unit[] = {"B", "KB", "MB", "GB", "TB"};
    double v = bytes;
    int u = 0;
    while (v >= 1024 && u < 4) v /= 1024, u++;
    char buf[32];
    snprintf(buf, sizeof buf, u < 3 ? "%.0f %s" : "%.2f %s", v, unit[u]);
    return buf;
}

inline std::string progressText(long long done, long long total, double seconds) {
    int percent = total > 0 ? (int)(100.0 * done / total) : 0;
    if (percent > 100) percent = 100;
    std::string out = "[" + std::string(percent / 4, '#') + std::string(25 - percent / 4, '-') + "] "
                    + std::to_string(percent) + "%";
    if (seconds < 1 || done <= 0) return out;
    double speed = done / seconds;
    long long left = total > done ? (long long)((total - done) / speed) : 0;
    char time[32];
    snprintf(time, sizeof time, "%lld:%02lld left", left / 60, left % 60);
    return out + "  " + formatSize((long long)speed) + "/s  " + time;
}

inline bool hasExt(const std::string& name, const char* ext) {
    size_t n = strlen(ext);
    return name.size() > n && !strcasecmp(name.c_str() + name.size() - n, ext);
}

inline bool isPackageName(const std::string& n) {
    return hasExt(n, ".nsp") || hasExt(n, ".nsz") || hasExt(n, ".xci") || hasExt(n, ".xcz");
}

// Runs every item once. Ones that need their base game are retried after the others, so order does not matter.
template <class Run>
std::vector<std::pair<std::string, std::string>> runQueue(std::vector<std::string> items, Run run) {
    std::vector<std::pair<std::string, std::string>> done;
    while (!items.empty()) {
        std::vector<std::string> later;
        size_t before = items.size();
        for (const auto& item : items) {
            std::string status = run(item);
            if (status.rfind("Cancelled", 0) == 0) { done.push_back({item, status}); return done; }
            if (status == "Install the base game first.") later.push_back(item);
            else done.push_back({item, status});
        }
        if (later.size() == before) {
            for (const auto& item : later) done.push_back({item, "Install the base game first."});
            break;
        }
        items = later;
    }
    return done;
}
