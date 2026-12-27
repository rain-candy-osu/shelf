#pragma once
// Builds an installable package (NSP) around a program and its control data, all in memory.
// The contents are not signed or encrypted, only the headers are sealed as the console expects.
// Plain C++ so it can be tested on a PC. Included after pfs0.hpp.
#include <array>

using NcaFiles = std::vector<std::pair<std::string, std::string>>;  // name, contents
struct NcaTools {
    std::array<uint8_t, 32> (*hash)(const void* data, size_t size);  // SHA-256
    void (*seal)(uint8_t* header);                                   // encrypts the first 0xC00 bytes in place
};

template <class T> void putAt(std::string& s, size_t at, T v) { memcpy(&s[at], &v, sizeof v); }
template <class T> void append(std::string& s, T v) { s.append((const char*)&v, sizeof v); }
inline void padTo(std::string& s, size_t block) { s.resize((s.size() + block - 1) / block * block); }

inline std::string hashBlocks(const NcaTools& t, const std::string& data, size_t block) {
    std::string out;
    for (size_t at = 0; at < data.size(); at += block) {
        auto h = t.hash(&data[at], std::min(block, data.size() - at));
        out.append((const char*)h.data(), h.size());
    }
    return out;
}

inline std::string pfs0(const NcaFiles& files) {
    std::vector<std::pair<std::string, uint64_t>> sizes;
    for (const auto& f : files) sizes.push_back({f.first, f.second.size()});
    std::string out = pfs0Header(sizes);
    for (const auto& f : files) out += f.second;
    return out;
}

// A RomFS with all files in its root.
inline std::string romfs(const NcaFiles& files) {
    constexpr uint32_t NONE = 0xFFFFFFFF;
    constexpr size_t DATA = 0x200;
    std::string out(DATA, 0), table;
    std::vector<uint32_t> buckets(std::max<size_t>(3, files.size() | 1), NONE);
    for (size_t i = 0; i < files.size(); i++) {
        const auto& [name, data] = files[i];
        uint32_t hash = 123456789;  // the root folder's offset is 0
        for (unsigned char c : name) hash = (hash >> 5 | hash << 27) ^ c;
        uint32_t entry = table.size(), next = entry + 0x20 + (name.size() + 3) / 4 * 4;
        uint32_t& bucket = buckets[hash % buckets.size()];
        padTo(out, 0x10);
        append<uint32_t>(table, 0);  // parent
        append<uint32_t>(table, i + 1 < files.size() ? next : NONE);
        append<uint64_t>(table, out.size() - DATA);
        append<uint64_t>(table, data.size());
        append<uint32_t>(table, bucket);
        append<uint32_t>(table, name.size());
        table += name;
        padTo(table, 4);
        bucket = entry;
        out += data;
    }
    padTo(out, 4);
    std::string dirBuckets, root, fileBuckets;
    for (uint32_t v : {0u, NONE, NONE}) append(dirBuckets, v);  // an empty path hashes to the first of three
    for (uint32_t v : {0u, NONE, NONE, files.empty() ? NONE : 0u, NONE, 0u}) append(root, v);
    for (uint32_t v : buckets) append(fileBuckets, v);
    size_t header = 0;
    auto field = [&](uint64_t v) { putAt(out, header, v); header += 8; };
    field(0x50);
    for (const std::string* part : {&dirBuckets, &root, &fileBuckets, &table}) {
        field(out.size()), field(part->size());
        out += *part;
    }
    field(DATA);
    return out;
}

class Nca {
    const NcaTools& t;
    std::string out = std::string(0xC00, 0);
    int sections = 0;

    // fs is the section's own 0x200 byte header.
    void section(std::string fs, size_t start) {
        padTo(out, 0x200);
        auto h = t.hash(fs.data(), fs.size());
        putAt<uint32_t>(out, 0x240 + sections * 0x10, start / 0x200);
        putAt<uint32_t>(out, 0x244 + sections * 0x10, out.size() / 0x200);
        putAt<uint8_t>(out, 0x248 + sections * 0x10, 1);
        putAt(out, 0x280 + sections * 0x20, h);
        memcpy(&out[0x400 + sections * 0x200], fs.data(), fs.size());
        sections++;
    }

    static std::string fsHeader(uint8_t type, uint8_t hashing) {
        std::string fs(0x200, 0);
        fs[0] = 2, fs[2] = type, fs[3] = hashing, fs[4] = 1;  // version 2, not encrypted
        return fs;
    }

public:
    explicit Nca(const NcaTools& tools) : t(tools) {}

    Nca& addPfs0(const NcaFiles& files, uint32_t block) {
        std::string data = pfs0(files), hashes = hashBlocks(t, data, block), fs = fsHeader(1, 2);
        size_t start = out.size();
        putAt(fs, 0x08, t.hash(hashes.data(), hashes.size()));
        putAt<uint32_t>(fs, 0x28, block);
        putAt<uint32_t>(fs, 0x2C, 2);  // layers: the hashes, then the data
        putAt<uint64_t>(fs, 0x38, hashes.size());
        padTo(hashes, 0x200);
        putAt<uint64_t>(fs, 0x40, hashes.size());
        putAt<uint64_t>(fs, 0x48, data.size());
        out += hashes + data;
        section(fs, start);
        return *this;
    }

    Nca& addRomfs(const NcaFiles& files) {
        constexpr size_t BLOCK = 0x4000;
        std::string level[6], fs = fsHeader(0, 3);  // five levels of hashes, then the data
        level[5] = romfs(files);
        uint64_t sizes[6] = {BLOCK, BLOCK, BLOCK, BLOCK, BLOCK, level[5].size()};
        padTo(level[5], BLOCK);
        for (int i = 4; i >= 0; i--) {
            level[i] = hashBlocks(t, level[i + 1], BLOCK);
            padTo(level[i], BLOCK);
            sizes[i] = level[i].size();
        }
        memcpy(&fs[0x08], "IVFC", 4);
        putAt<uint32_t>(fs, 0x0C, 0x20000);
        putAt<uint32_t>(fs, 0x10, 0x20);
        putAt<uint32_t>(fs, 0x14, 7);
        uint64_t at = 0;
        size_t start = out.size();
        for (int i = 0; i < 6; i++) {
            putAt<uint64_t>(fs, 0x18 + i * 0x18, at);
            putAt<uint64_t>(fs, 0x20 + i * 0x18, sizes[i]);
            putAt<uint32_t>(fs, 0x28 + i * 0x18, 14);  // log2 of BLOCK
            at += level[i].size();
            out += level[i];
        }
        putAt(fs, 0xC8, t.hash(level[0].data(), level[0].size()));
        section(fs, start);
        return *this;
    }

    // type: 0 program, 1 meta, 2 control
    std::string finish(uint8_t type, uint64_t title) {
        memcpy(&out[0x200], "NCA3", 4);
        out[0x205] = type;
        putAt<uint64_t>(out, 0x208, out.size());
        putAt<uint64_t>(out, 0x210, title);
        putAt<uint32_t>(out, 0x21C, 0x000C1100);  // SDK version
        t.seal((uint8_t*)&out[0]);
        return out;
    }
};

// The whole package of an application, from its finished program and control NCAs.
inline std::string applicationPackage(const NcaTools& t, uint64_t title, const std::string& program, const std::string& control) {
    NcaFiles files;
    auto add = [&](const std::string& nca, const char* ext) {
        auto h = t.hash(nca.data(), nca.size());
        std::string name;
        char hex[3];
        for (int i = 0; i < 16; i++) snprintf(hex, sizeof hex, "%02x", h[i]), name += hex;
        files.push_back({name + ext, nca});
        return h;
    };
    std::string cnmt(0x30, 0);
    putAt<uint64_t>(cnmt, 0x00, title);
    putAt<uint8_t>(cnmt, 0x0C, 0x80);   // an application
    putAt<uint16_t>(cnmt, 0x0E, 0x10);  // extended header size
    putAt<uint16_t>(cnmt, 0x10, 2);     // contents
    putAt<uint64_t>(cnmt, 0x20, title | 0x800);  // its updates
    for (auto [nca, type] : {std::pair(&program, 1), std::pair(&control, 3)}) {
        auto h = add(*nca, ".nca");
        append(cnmt, h);
        cnmt.append((const char*)h.data(), 16);
        append<uint32_t>(cnmt, nca->size());
        append<uint32_t>(cnmt, type << 16);  // size (high byte), attributes, type, program index
    }
    cnmt.resize(cnmt.size() + 0x20);  // digest
    char name[40];
    snprintf(name, sizeof name, "Application_%016llx.cnmt", (unsigned long long)title);
    add(Nca(t).addPfs0({{name, cnmt}}, 0x1000).finish(1, title), ".cnmt.nca");
    return pfs0(files);
}
