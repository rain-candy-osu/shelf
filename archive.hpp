#pragma once
// Reads zip, rar, 7z and tar files through libarchive. Testable on a PC.
#include <archive.h>
#include <archive_entry.h>
#include <sys/stat.h>
#include <cstring>
#include <functional>
#include <string>
#include "copy.hpp"

// An entry may only land inside the destination folder.
inline bool safeEntry(const std::string& name) {
    if (name.empty() || name[0] == '/' || name.find(':') != std::string::npos || name.find('\\') != std::string::npos) return false;
    return ("/" + name + "/").find("/../") == std::string::npos;
}

inline archive* openArchive(const std::string& path) {
    archive* a = archive_read_new();
    archive_read_support_format_all(a);
    archive_read_support_filter_all(a);
    if (archive_read_open_filename(a, path.c_str(), 0x10000) == ARCHIVE_OK) return a;
    archive_read_free(a);
    return nullptr;
}

// Returns the start of one file in the archive, or "" if it is not there.
inline std::string readEntry(const std::string& path, const char* name, size_t max = 0x10000) {
    std::string out;
    archive* a = openArchive(path);
    if (!a) return out;
    archive_entry* e;
    while (archive_read_next_header(a, &e) == ARCHIVE_OK) {
        const char* n = archive_entry_pathname(e);
        if (!n || strcmp(n, name)) continue;
        out.resize(max);
        la_ssize_t got = archive_read_data(a, &out[0], max);
        out.resize(got > 0 ? got : 0);
        break;
    }
    archive_read_free(a);
    return out;
}

// Reads the whole archive. Returns the size of its files, or -1 if any of it is damaged.
inline long long archiveSize(const std::string& path) {
    archive* a = openArchive(path);
    if (!a) return -1;
    archive_entry* e;
    static char buf[0x10000];
    long long total = 0;
    la_ssize_t n = 0;
    int rc;
    while (n >= 0 && (rc = archive_read_next_header(a, &e)) >= ARCHIVE_WARN && rc != ARCHIVE_EOF)
        while ((n = archive_read_data(a, buf, sizeof buf)) > 0) total += n;
    archive_read_free(a);
    return n < 0 || rc != ARCHIVE_EOF ? -1 : total;
}

// Extracts into dir (ends in '/'), which must exist. Never overwrites. Names starting with `skip` are left out.
// tick is given each chunk size and returns false to stop. Returns an error or "".
inline std::string extractArchive(const std::string& path, const std::string& dir, const char* skip = nullptr,
                                  const std::function<bool(size_t)>& tick = nullptr) {
    archive* a = openArchive(path);
    if (!a) return "This is not a readable archive.";
    std::string error;
    archive_entry* e;
    static char buf[0x10000];
    int rc;
    while (error.empty() && (rc = archive_read_next_header(a, &e)) != ARCHIVE_EOF) {
        if (rc < ARCHIVE_WARN) { error = "The archive is damaged."; break; }
        const char* raw = archive_entry_pathname(e);
        // Skipping it would report success with a file missing, and a restore would then drop it from the save.
        if (!raw || !*raw) { error = "The archive has a file name that cannot be read."; break; }
        std::string name = raw;
        if (name.rfind("./", 0) == 0) name.erase(0, 2);
        while (!name.empty() && name.back() == '/') name.pop_back();
        if (name.empty() || name == ".") continue;
        if (!safeEntry(name)) { error = "The archive has an unsafe file name."; break; }
        if (skip && name.rfind(skip, 0) == 0) continue;
        for (size_t at = name.find('/'); at != std::string::npos; at = name.find('/', at + 1))
            mkdir((dir + name.substr(0, at)).c_str(), 0777);  // parents
        std::string target = dir + name;
        if (archive_entry_filetype(e) == AE_IFDIR) { mkdir(target.c_str(), 0777); continue; }
        if (archive_entry_filetype(e) != AE_IFREG) continue;  // no links or devices
        struct stat st;
        if (!stat(target.c_str(), &st)) { error = "Something with that name is already there."; break; }
        FILE* out = fopen(target.c_str(), "wb");
        if (!out) { error = "Cannot create a file."; break; }
        la_ssize_t n;
        uint64_t at = 0;
        while (error.empty() && (n = archive_read_data(a, buf, sizeof buf)) != 0) {
            if (n < 0) error = "The archive is damaged or password protected.";
            else if (!bigWrite(out, target, at, buf, n)) error = "Writing failed. Check the free space.";
            else if (tick && !tick(n)) error = "Cancelled.";
        }
        if (out && fclose(out) && error.empty()) error = "Writing failed. Check the free space.";
        if (!error.empty()) remove(target.c_str());
    }
    archive_read_free(a);
    return error;
}
