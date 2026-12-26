#pragma once
// NSP (PFS0) file table. Plain C++ so it can be tested on a PC.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

struct PfsFile { std::string name; uint64_t offset, size; };  // offset is from the start of the NSP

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
