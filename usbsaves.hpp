#pragma once
// Read-only "Saves" drive: /<user>/<game>/<save files>. Included by usb.hpp.
#include <map>

struct SavesStorage final : haze::FileSystemProxyImpl {
    // The ':' cannot appear in an SD card name, so these paths never clash with the SD drive's.
    static constexpr const char* NAME = "shelfsaves:";
    std::map<std::string, std::map<std::string, Save>> users;  // user folder -> game folder -> save

    explicit SavesStorage(const std::vector<Save>& saves) {
        std::map<std::string, std::string> folders;  // uid -> folder, so equal nicknames stay apart
        for (const Save& s : saves) {
            std::string uid((const char*)&s.uid, sizeof s.uid);
            if (!folders.count(uid)) {
                std::string name = safeName(s.user);
                while (users.count(name)) name += " (2)";
                folders[uid] = name;
                users[name];
            }
            char id[20];
            snprintf(id, sizeof id, " [%016lX]", s.id);
            users[folders[uid]][safeName(s.game) + id] = s;
        }
    }
    ~SavesStorage() { close(); }

    const char* GetName() const override { return NAME; }
    const char* GetDisplayName() const override { return "Saves (read-only)"; }

private:
    FsFileSystem fs = {};
    const Save* mounted = nullptr;
    std::map<FsDir*, std::pair<std::vector<std::string>, size_t>> lists;  // open virtual folders

    static Result fail() { return MAKERESULT(Module_Libnx, LibnxError_BadInput); }

    void close() {
        if (mounted) fsFsClose(&fs);
        mounted = nullptr;
    }

    // Splits a path into user, game and the path inside that save. Returns how deep it is: 0, 1 or 2.
    static int split(const char* path, std::string& user, std::string& game, char (&inner)[FS_MAX_PATH]) {
        std::string p = path;
        size_t at = p.find(NAME);
        p = at == std::string::npos ? "" : p.substr(at + strlen(NAME));
        while (!p.empty() && p[0] == '/') p.erase(0, 1);
        if (p.empty()) return 0;
        size_t a = p.find('/');
        user = p.substr(0, a);
        if (a == std::string::npos) return 1;
        size_t b = p.find('/', a + 1);
        game = p.substr(a + 1, b == std::string::npos ? b : b - a - 1);
        snprintf(inner, sizeof inner, "%s", b == std::string::npos ? "/" : p.c_str() + b);
        return 2;
    }

    bool open(const std::string& user, const std::string& game) {
        auto u = users.find(user);
        if (u == users.end()) return false;
        auto g = u->second.find(game);
        if (g == u->second.end()) return false;
        if (mounted == &g->second) return true;
        close();
        FsSaveDataAttribute attr = {};
        attr.application_id = g->second.id;
        attr.uid = g->second.uid;
        attr.save_data_type = FsSaveDataType_Account;
        if (R_FAILED(fsOpenReadOnlySaveDataFileSystem(&fs, FsSaveDataSpaceId_User, &attr))) return false;
        mounted = &g->second;
        return true;
    }

public:
    Result GetTotalSpace(const char*, s64* out) override { *out = 1LL << 32; return 0; }
    Result GetFreeSpace(const char*, s64* out) override { *out = 0; return 0; }

    Result GetEntryType(const char* path, FsDirEntryType* out) override {
        std::string user, game;
        char inner[FS_MAX_PATH] = {};
        int depth = split(path, user, game, inner);
        *out = FsDirEntryType_Dir;
        if (depth == 0) return 0;
        if (depth == 1) return users.count(user) ? 0 : fail();
        if (!strcmp(inner, "/")) return users[user].count(game) ? 0 : fail();
        return open(user, game) ? fsFsGetEntryType(&fs, inner, out) : fail();
    }

    Result OpenDirectory(const char* path, u32 mode, FsDir* out) override {
        std::string user, game;
        char inner[FS_MAX_PATH] = {};
        int depth = split(path, user, game, inner);
        if (depth == 2) return open(user, game) ? fsFsOpenDirectory(&fs, inner, mode, out) : fail();
        std::vector<std::string> names;
        if (depth == 0) for (const auto& u : users) names.push_back(u.first);
        else for (const auto& g : users[user]) names.push_back(g.first);
        lists[out] = {names, 0};
        return 0;
    }
    Result ReadDirectory(FsDir* d, s64* count, size_t max, FsDirectoryEntry* buf) override {
        auto it = lists.find(d);
        if (it == lists.end()) return fsDirRead(d, count, max, buf);
        auto& [names, pos] = it->second;
        size_t n = 0;
        for (; n < max && pos < names.size(); n++, pos++) {
            buf[n] = {};
            snprintf(buf[n].name, sizeof buf[n].name, "%s", names[pos].c_str());
            buf[n].type = FsDirEntryType_Dir;
        }
        *count = n;
        return 0;
    }
    Result GetDirectoryEntryCount(FsDir* d, s64* out) override {
        auto it = lists.find(d);
        if (it == lists.end()) return fsDirGetEntryCount(d, out);
        *out = it->second.first.size();
        return 0;
    }
    void CloseDirectory(FsDir* d) override {
        if (!lists.erase(d)) fsDirClose(d);
    }

    Result OpenFile(const char* path, u32 mode, FsFile* out) override {
        std::string user, game;
        char inner[FS_MAX_PATH] = {};
        if ((mode & FsOpenMode_Write) || split(path, user, game, inner) != 2 || !open(user, game)) return fail();
        return fsFsOpenFile(&fs, inner, mode, out);
    }
    Result GetFileSize(FsFile* f, s64* out) override { return fsFileGetSize(f, out); }
    Result ReadFile(FsFile* f, s64 off, void* buf, u64 size, u32 opt, u64* got) override { return fsFileRead(f, off, buf, size, opt, got); }
    void CloseFile(FsFile* f) override { fsFileClose(f); }

    // Everything that would change a save is refused.
    Result CreateFile(const char*, s64, u32) override { return fail(); }
    Result DeleteFile(const char*) override { return fail(); }
    Result RenameFile(const char*, const char*) override { return fail(); }
    Result SetFileSize(FsFile*, s64) override { return fail(); }
    Result WriteFile(FsFile*, s64, const void*, u64, u32) override { return fail(); }
    Result CreateDirectory(const char*) override { return fail(); }
    Result DeleteDirectoryRecursively(const char*) override { return fail(); }
    Result RenameDirectory(const char*, const char*) override { return fail(); }
};
