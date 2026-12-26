#pragma once
// File tables of NSP (PFS0) and XCI (HFS0) packages. Plain C++ so they can be tested on a PC.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

struct PfsFile { std::string name; uint64_t offset, size; };  // offset is from the start of the NSP

// The header of an NSP holding these files back to back.
inline std::string pfs0Header(const std::vector<std::pair<std::string, uint64_t>>& files) {
    std::string names, entries, out = "PFS0";
    auto le = [](std::string& s, uint64_t v, int n) { while (n--) s += (char)v, v >>= 8; };
    uint64_t at = 0;
    for (const auto& f : files) {
        le(entries, at, 8), le(entries, f.second, 8), le(entries, names.size(), 4), le(entries, 0, 4);
        names += f.first + '\0';
        at += f.second;
    }
    while ((16 + entries.size() + names.size()) % 0x20) names += '\0';
    le(out, files.size(), 4), le(out, names.size(), 4), le(out, 0, 4);
    return out + entries + names;
}

inline bool readPfs0(FILE* f, std::vector<PfsFile>& out) {
    struct { char magic[4]; uint32_t count, names, reserved; } h;
    struct Raw { uint64_t offset, size; uint32_t name, reserved; };
    if (fseeko(f, 0, SEEK_END)) return false;
    uint64_t total = ftello(f);
    if (fseeko(f, 0, SEEK_SET) || fread(&h, sizeof h, 1, f) != 1 || memcmp(h.magic, "PFS0", 4)) return false;
    if (!h.count || h.count > 1000 || !h.names || h.names > 0x10000) return false;
    std::vector<Raw> raw(h.count);
    std::vector<char> names(h.names);
    if (fread(raw.data(), sizeof(Raw), h.count, f) != h.count || fread(names.data(), 1, h.names, f) != h.names) return false;
    uint64_t data = sizeof h + sizeof(Raw) * (uint64_t)h.count + h.names;
    out.clear();
    for (const Raw& r : raw) {
        if (r.name >= h.names || !memchr(&names[r.name], 0, h.names - r.name)) return false;
        if (data > total || r.offset > total - data || r.size > total - data - r.offset) return false;
        out.push_back({&names[r.name], data + r.offset, r.size});
    }
    return true;
}

// One HFS0 table at `at`. Offsets in `out` are from the start of the file.
inline bool readHfs0(FILE* f, uint64_t at, uint64_t total, std::vector<PfsFile>& out) {
    struct { char magic[4]; uint32_t count, names, reserved; } h;
    struct Raw { uint64_t offset, size; uint32_t name, hashed; uint64_t reserved; uint8_t hash[32]; };
    if (at > total || fseeko(f, at, SEEK_SET) || fread(&h, sizeof h, 1, f) != 1 || memcmp(h.magic, "HFS0", 4)) return false;
    if (!h.count || h.count > 1000 || !h.names || h.names > 0x10000) return false;
    std::vector<Raw> raw(h.count);
    std::vector<char> names(h.names);
    if (fread(raw.data(), sizeof(Raw), h.count, f) != h.count || fread(names.data(), 1, h.names, f) != h.names) return false;
    uint64_t data = at + sizeof h + sizeof(Raw) * (uint64_t)h.count + h.names;
    out.clear();
    for (const Raw& r : raw) {
        if (r.name >= h.names || !memchr(&names[r.name], 0, h.names - r.name)) return false;
        if (data > total || r.offset > total - data || r.size > total - data - r.offset) return false;
        out.push_back({&names[r.name], data + r.offset, r.size});
    }
    return true;
}

// The files of an XCI's "secure" partition, which holds the game. A dump may start with a 0x1000 byte key area.
inline bool readXci(FILE* f, std::vector<PfsFile>& out) {
    if (fseeko(f, 0, SEEK_END)) return false;
    uint64_t total = ftello(f);
    for (uint64_t base : {0ull, 0x1000ull}) {
        char magic[4];
        uint64_t root;
        if (fseeko(f, base + 0x100, SEEK_SET) || fread(magic, 1, 4, f) != 4 || memcmp(magic, "HEAD", 4)) continue;
        std::vector<PfsFile> partitions;
        if (fseeko(f, base + 0x130, SEEK_SET) || fread(&root, 8, 1, f) != 1 || root > total
            || !readHfs0(f, base + root, total, partitions)) return false;
        for (const auto& p : partitions)
            if (p.name == "secure") return readHfs0(f, p.offset, total, out);
        return false;
    }
    return false;
}

inline bool readPackage(FILE* f, std::vector<PfsFile>& out) { return readPfs0(f, out) || readXci(f, out); }
