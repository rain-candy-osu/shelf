#pragma once
// Plain POSIX folder copy, so it can be tested on a PC.
#include <dirent.h>
#include <unistd.h>
#include <vector>
#include <sys/stat.h>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <strings.h>
#include <string>

// Makes a string usable as a FAT folder name.
inline std::string safeName(std::string s) {
    for (char& c : s)
        if ((unsigned char)c < 32 || std::string("\\/:*?\"<>|").find(c) != std::string::npos) c = '_';
    if (s.size() > 80) {
        size_t n = 80;
        while (n && (s[n] & 0xC0) == 0x80) n--;  // do not split a UTF-8 character
        s.resize(n);
    }
    while (!s.empty() && (s.back() == '.' || s.back() == ' ')) s.pop_back();
    return s.empty() ? "unnamed" : s;
}

// For names Shelf makes on the SD card: some cards leave non-English ones out of folder listings.
// Accented Latin letters lose the accent, anything else becomes '_'.
inline std::string asciiName(const std::string& s) {
    static const char plain[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo_ouuuuyty";  // U+00C0 to U+00FF
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        unsigned char c = s[i], next = i + 1 < s.size() ? s[i + 1] : 0;
        if (c < 0x80) out += c;
        else if (c == 0xC3 && (next & 0xC0) == 0x80) out += plain[next - 0x80], i++;
        else if ((c & 0xC0) != 0x80) out += '_';  // one for each character, not each byte
    }
    return out;
}

// For searching: lower case, and without accents on Latin letters, so "pokemon" finds "Pokémon".
inline std::string searchKey(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        unsigned char c = s[i], next = i + 1 < s.size() ? s[i + 1] : 0;
        if (c == 0xC3 && (next & 0xC0) == 0x80) out += asciiName(s.substr(i++, 2));
        else if (c == 0xD0 && next >= 0x90 && next < 0xA0) out += c, out += next + 0x20, i++;  // Cyrillic capitals, in two ranges
        else if (c == 0xD0 && next >= 0xA0 && next < 0xB0) out += (char)0xD1, out += next - 0x20, i++;
        else out += c;
    }
    for (char& c : out) if (c >= 'A' && c <= 'Z') c += 32;
    return out;
}

struct Match { int at = -1, nth = 0, total = 0; };

// The first name at or after `from` that contains the text, going round at the end.
inline Match findMatch(const std::vector<std::string>& names, const std::string& text, int from) {
    Match m;
    std::string key = searchKey(text);
    int first = -1, firstAfter = -1, nthAfter = 0;
    for (int i = 0; i < (int)names.size(); i++) {
        if (searchKey(names[i]).find(key) == std::string::npos) continue;
        m.total++;
        if (first < 0) first = i;
        if (firstAfter < 0 && i >= from) firstAfter = i, nthAfter = m.total;
    }
    m.at = firstAfter < 0 ? first : firstAfter;
    m.nth = firstAfter < 0 ? (first >= 0) : nthAfter;
    return m;
}

// FAT32 cards cannot hold a file over 4 GB. The console keeps a bigger one as a folder of parts this size.
inline uint64_t fatLimit = 0xFFFF0000;  // only the tests change it
// Set on the console: turns a closed file into a split one, which can then keep growing.
inline bool (*splitBig)(const std::string& path) = nullptr;

// Set while writing a save in pieces: called with every file closed each time about commitEvery bytes were written.
inline bool (*commitNow)() = nullptr;
inline uint64_t commitEvery = 0, uncommitted = 0;

// fwrite at offset `at`, splitting the file when it fills the first part. f is reopened, and null if that failed.
inline bool bigWrite(FILE*& f, const std::string& path, uint64_t& at, const void* data, size_t n) {
    const char* from = (const char*)data;
    if (splitBig && at < fatLimit && at + n >= fatLimit) {
        size_t head = fatLimit - at;
        if (fwrite(from, 1, head, f) != head) return false;
        int closed = fclose(f);
        f = nullptr;
        if (closed || !splitBig(path) || !(f = fopen(path.c_str(), "r+b")) || fseeko(f, fatLimit, SEEK_SET)) return false;
        from += head, at += head, n -= head;
    }
    at += n;
    if (fwrite(from, 1, n, f) != n) return false;
    // A save counts whole 16 KB blocks.
    if (!commitNow || (uncommitted += (n + 0x3FFF) & ~(size_t)0x3FFF) < commitEvery) return true;
    uncommitted = 0;
    int closed = fclose(f);
    f = nullptr;
    return !closed && commitNow() && (f = fopen(path.c_str(), "r+b")) && !fseeko(f, at, SEEK_SET);
}

// Set to watch a copy. It is given each chunk size and returns false to stop.
inline bool (*copyTick)(size_t) = nullptr;

inline bool copyFile(const std::string& src, const std::string& dst) {
    FILE* in = fopen(src.c_str(), "rb");
    if (!in) return false;
    FILE* out = fopen(dst.c_str(), "wb");
    if (!out) { fclose(in); return false; }
    static char buf[64 * 1024];
    size_t n;
    uint64_t at = 0;
    bool ok = true;
    while (ok && (n = fread(buf, 1, sizeof buf, in)) > 0) ok = bigWrite(out, dst, at, buf, n) && (!copyTick || copyTick(n));
    ok = ok && !ferror(in);
    fclose(in);
    return out && fclose(out) == 0 && ok;
}

// Copies the contents of src into the existing folder dst. Both end in '/'. Stops at the first error.
inline bool copyTree(const std::string& src, const std::string& dst) {
    DIR* d = opendir(src.c_str());
    if (!d) return false;
    bool ok = true;
    while (ok) {
        errno = 0;
        dirent* e = readdir(d);
        if (!e) { ok = errno == 0; break; }
        std::string name = e->d_name;
        if (name == "." || name == "..") continue;
        struct stat st;
        if (stat((src + name).c_str(), &st)) ok = false;
        else if (S_ISDIR(st.st_mode))
            ok = mkdir((dst + name).c_str(), 0777) == 0 && copyTree(src + name + "/", dst + name + "/");
        else ok = copyFile(src + name, dst + name);
    }
    closedir(d);
    return ok;
}

inline long long treeSize(const std::string& path) {
    struct stat st;
    if (stat(path.c_str(), &st)) return 0;
    if (!S_ISDIR(st.st_mode)) return st.st_size;
    long long total = 0;
    if (DIR* d = opendir(path.c_str())) {
        while (dirent* e = readdir(d)) {
            std::string name = e->d_name;
            if (name != "." && name != "..") total += treeSize(path + "/" + name);
        }
        closedir(d);
    }
    return total;
}

// Deletes everything inside dir (ends in '/'), keeping dir itself.
inline bool removeContents(const std::string& dir) {
    DIR* d = opendir(dir.c_str());
    if (!d) return false;
    std::vector<std::string> names;  // read all first: do not delete while iterating
    errno = 0;
    while (dirent* e = readdir(d)) {
        std::string name = e->d_name;
        if (name != "." && name != "..") names.push_back(name);
    }
    bool ok = errno == 0;
    closedir(d);
    for (const auto& name : names) {
        std::string path = dir + name;
        struct stat st;
        if (!ok || stat(path.c_str(), &st)) return false;
        if (S_ISDIR(st.st_mode)) ok = removeContents(path + "/") && rmdir(path.c_str()) == 0;
        else ok = unlink(path.c_str()) == 0;
    }
    return ok;
}

// Copies or moves a file or folder into dir (ends in '/'). Never overwrites. Returns an error or "".
inline std::string paste(const std::string& src, const std::string& dir, bool move) {
    struct stat st, other;
    if (stat(src.c_str(), &st)) return "The source no longer exists.";
    bool folder = S_ISDIR(st.st_mode);
    std::string inside = src + "/", dst = dir + src.substr(src.rfind('/') + 1);
    if (folder && !strncasecmp(dir.c_str(), inside.c_str(), inside.size())) return "A folder cannot go inside itself.";
    if (!stat(dst.c_str(), &other)) return "Something with that name is already there.";
    if (move) return rename(src.c_str(), dst.c_str()) ? "Move failed." : "";

    // Copy under a temporary name, so a half-finished copy is never mistaken for a whole one.
    std::string partial = dst + ".partial";
    if (!stat(partial.c_str(), &other)) return "Remove the old .partial item first.";
    bool ok = folder ? mkdir(partial.c_str(), 0777) == 0 && copyTree(inside, partial + "/") : copyFile(src, partial);
    if (ok && !rename(partial.c_str(), dst.c_str())) return "";
    if (folder) { removeContents(partial + "/"); rmdir(partial.c_str()); }
    else unlink(partial.c_str());
    return "Copy failed. Check the free space.";
}
