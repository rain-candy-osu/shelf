#pragma once
// Reads an NSP that arrives once, in order, and hands out each file's bytes. Testable on a PC.
#include <algorithm>
#include <functional>
#include "pfs0.hpp"

struct NspStream {
    std::vector<PfsFile> files;  // in the order they arrive
    std::function<bool(const std::vector<PfsFile>&)> onTable;
    std::function<bool(const PfsFile&, uint64_t at, const uint8_t*, size_t)> onData;  // at: offset in the file

    bool done() const { return parsed && next == files.size(); }

    bool feed(const uint8_t* p, size_t n) {
        while (n && !parsed) {
            size_t take = std::min(n, (size_t)(need - head.size()));
            head.insert(head.end(), p, p + take);
            p += take, n -= take, pos += take;
            if (head.size() == need && !parse()) return false;
        }
        while (n && next < files.size()) {
            const PfsFile& f = files[next];
            if (pos < f.offset) {  // padding between files
                size_t skip = std::min<uint64_t>(n, f.offset - pos);
                p += skip, n -= skip, pos += skip;
                continue;
            }
            size_t take = std::min<uint64_t>(n, f.offset + f.size - pos);
            if (take && !onData(f, pos - f.offset, p, take)) return false;
            p += take, n -= take, pos += take;
            if (pos == f.offset + f.size) next++;
        }
        return true;
    }

private:
    std::vector<uint8_t> head;
    uint64_t need = 16, pos = 0;
    size_t next = 0;
    bool parsed = false;

    bool parse() {
        uint32_t count, names;
        memcpy(&count, &head[4], 4);
        memcpy(&names, &head[8], 4);
        if (memcmp(head.data(), "PFS0", 4) || !count || count > 1000 || !names || names > 0x10000) return false;
        uint64_t data = 16 + 24ull * count + names;
        if (need < data) { need = data; return true; }
        const char* table = (const char*)&head[16 + 24 * count];
        for (uint32_t i = 0; i < count; i++) {
            uint64_t off, size;
            uint32_t name;
            memcpy(&off, &head[16 + 24 * i], 8);
            memcpy(&size, &head[24 + 24 * i], 8);
            memcpy(&name, &head[32 + 24 * i], 4);
            if (name >= names || !memchr(table + name, 0, names - name) || off >> 48 || size >> 48) return false;
            files.push_back({table + name, data + off, size});
        }
        std::sort(files.begin(), files.end(), [](const PfsFile& a, const PfsFile& b) { return a.offset < b.offset; });
        for (size_t i = 1; i < files.size(); i++)
            if (files[i].offset < files[i - 1].offset + files[i - 1].size) return false;
        parsed = true;
        return onTable(files);
    }
};
