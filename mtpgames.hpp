#pragma once
// Read-only "Installed games" drive: every installed part appears as an NSP, built while it is read.
// Included by usb.hpp after SdStorage.

struct GamesStorage final : haze::FileSystemProxyImpl {
    struct Game { NcmContentMetaKey key; NcmStorageId storage; u64 size; };
    std::map<std::string, Game> games;  // file name -> what it is. ncm must stay initialized.
    std::map<FsFile*, std::unique_ptr<NspView>> open;
    std::map<FsDir*, std::map<std::string, Game>::iterator> lists;

    GamesStorage() {
        NsApplicationRecord records[32];
        s32 n = 0, offset = 0;
        while (R_SUCCEEDED(nsListApplicationRecord(records, 32, offset, &n)) && n > 0) {
            for (int i = 0; i < n; i++) {
                u64 app = records[i].application_id;
                std::vector<Meta> metas;
                if (!readRecord(app, metas)) continue;
                std::string name = gameName(app);
                for (const Meta& m : metas) {
                    if (m.storage != NcmStorageId_SdCard && m.storage != NcmStorageId_BuiltInUser) continue;
                    NspView view;
                    NcmContentMetaKey key = keyOf(m);
                    if (buildNsp(key, (NcmStorageId)m.storage, view).empty())
                        games[dumpName(name, m.id, m.version, m.type)] = {key, (NcmStorageId)m.storage, view.size};
                }
            }
            offset += n;
        }
    }

    static Result fail() { return MAKERESULT(Module_Libnx, LibnxError_BadInput); }
    static std::string leaf(const char* p) {
        const char* slash = strrchr(p, '/');
        const char* name = slash ? slash + 1 : p;
        return strchr(name, ':') ? "" : name;
    }

    const char* GetName() const override { return "shelfgames:"; }
    const char* GetDisplayName() const override { return "Installed games (read-only)"; }
    Result GetTotalSpace(const char*, s64* out) override { *out = 1LL << 38; return 0; }
    Result GetFreeSpace(const char*, s64* out) override { *out = 0; return 0; }
    Result GetEntryType(const char* p, FsDirEntryType* out) override {
        std::string name = leaf(p);
        *out = name.empty() ? FsDirEntryType_Dir : FsDirEntryType_File;
        return name.empty() || games.count(name) ? 0 : fail();
    }
    Result OpenDirectory(const char*, u32, FsDir* out) override { lists[out] = games.begin(); return 0; }
    Result ReadDirectory(FsDir* d, s64* count, size_t max, FsDirectoryEntry* buf) override {
        auto& it = lists[d];
        size_t n = 0;
        for (; n < max && it != games.end(); n++, ++it) {
            buf[n] = {};
            snprintf(buf[n].name, sizeof buf[n].name, "%s", it->first.c_str());
            buf[n].type = FsDirEntryType_File;
            buf[n].file_size = it->second.size;
        }
        *count = n;
        return 0;
    }
    Result GetDirectoryEntryCount(FsDir*, s64* out) override { *out = games.size(); return 0; }
    void CloseDirectory(FsDir* d) override { lists.erase(d); }
    Result OpenFile(const char* p, u32 mode, FsFile* out) override {
        auto it = games.find(leaf(p));
        if ((mode & FsOpenMode_Write) || it == games.end()) return fail();
        auto view = std::make_unique<NspView>();
        if (!buildNsp(it->second.key, it->second.storage, *view).empty()) return fail();
        open[out] = std::move(view);
        return 0;
    }
    Result GetFileSize(FsFile* f, s64* out) override {
        if (!open.count(f)) return fail();
        *out = open[f]->size;
        return 0;
    }
    Result ReadFile(FsFile* f, s64 off, void* buf, u64 size, u32, u64* got) override {
        if (!open.count(f) || off < 0) return fail();
        NspView& v = *open[f];
        u64 n = (u64)off >= v.size ? 0 : std::min<u64>(size, v.size - off);
        if (n && !v.read(off, buf, n)) return fail();
        *got = n;
        return 0;
    }
    void CloseFile(FsFile* f) override { open.erase(f); }

    Result CreateFile(const char*, s64, u32) override { return fail(); }
    Result DeleteFile(const char*) override { return fail(); }
    Result RenameFile(const char*, const char*) override { return fail(); }
    Result SetFileSize(FsFile*, s64) override { return fail(); }
    Result WriteFile(FsFile*, s64, const void*, u64, u32) override { return fail(); }
    Result CreateDirectory(const char*) override { return fail(); }
    Result DeleteDirectoryRecursively(const char*) override { return fail(); }
    Result RenameDirectory(const char*, const char*) override { return fail(); }
};
