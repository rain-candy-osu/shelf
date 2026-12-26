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

// DBI's progress line, in its colours: "12.5/158.0 MB, 8%, avg. 15.0 (cur. 15.35) MB/sec, 00:04 sec".
// current is in bytes a second. A total of 0 means it is not known.
inline std::string progressText(long long done, long long total, double seconds, double current) {
    constexpr double MB = 1 << 20;
    char text[200];
    if (total <= 0) {
        snprintf(text, sizeof text, "%.1f MB", done / MB);
        return text;
    }
    int percent = done >= total ? 100 : (int)(100.0 * done / total);
    int n = snprintf(text, sizeof text, "\x1b[36;1m%.1f\x1b[37;1m/%.1f MB, \x1b[32;1m%d%%\x1b[37;1m", done / MB, total / MB, percent);
    if (seconds >= 1 && done > 0) {
        double speed = done / seconds;
        long long left = total > done ? (long long)((total - done) / speed) : 0;
        snprintf(text + n, sizeof text - n, ", \x1b[33;1mavg. %.1f (cur. %.2f)\x1b[37;1m MB/sec, \x1b[35;1m%02lld:%02lld\x1b[37;1m sec",
                 speed / MB, current / MB, left / 60, left % 60);
    }
    return text;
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
