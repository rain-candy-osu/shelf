#pragma once
// Decides what a title's record should contain after an install. Plain C++ so it can be tested.
#include <cstdint>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

struct Meta { uint64_t id; uint32_t version; uint8_t type, storage; };

// type: 0x80 base game, 0x81 update, 0x82 add-on. storage: 4 is system memory, 5 the SD card.
// next keeps every other entry; old receives the version being replaced (id 0 if none).
inline std::string planRecords(const std::vector<Meta>& now, const Meta& add, std::vector<Meta>& next, Meta& old) {
    old = {};
    next.clear();
    if (add.type == 0x80 && !now.empty()) return "Something for this title is already installed. Delete it first.";
    bool base = add.type == 0x80;
    for (const Meta& m : now) {
        if (m.type == 0x80) base = true;
        if (m.id != add.id) { next.push_back(m); continue; }
        if (m.version >= add.version) return "This version or a newer one is already installed.";
        if (m.storage != add.storage) return "The older version is on the other storage. Move the title first.";
        if (old.id) return "Several versions are installed. Delete them first.";
        old = m;
    }
    if (!base) return "Install the base game first.";
    next.push_back(add);
    return "";
}

// Newest version per base title in a "id|...|version" list. Add-on lines are ignored.
inline std::map<uint64_t, uint32_t> latestVersions(const std::string& list) {
    std::map<uint64_t, uint32_t> out;
    for (size_t at = 0, end; at < list.size(); at = end + 1) {
        end = list.find('\n', at);
        if (end == std::string::npos) end = list.size();
        std::string line = list.substr(at, end - at);
        size_t bar = line.rfind('|');
        if (bar == std::string::npos) continue;
        uint64_t id = strtoull(line.c_str(), nullptr, 16);
        uint32_t version = strtoul(line.c_str() + bar + 1, nullptr, 10);
        if (!id || ((id & 0x1FFF) != 0 && (id & 0x1FFF) != 0x800)) continue;
        uint32_t& best = out[id & ~0x1FFFull];
        if (version > best) best = version;
    }
    return out;
}
