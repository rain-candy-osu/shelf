#pragma once
// "Install" drive: an NSP copied to it is installed as it arrives. Included by usb.hpp.
#include "nspstream.hpp"

struct Stage {
    NspStream stream;
    NcmContentStorage cs = {};
    std::vector<NcmContentId> added;
    NcmPlaceHolderId ph = {};
    NcmContentId id = {};
    Sha256Context sha;
    bool writing = false, has = false, keep = false;
    u64 received = 0, staged = 0;
    std::string name, error;
    TicketFiles tickets;

    ~Stage() {
        if (writing) ncmContentStorageDeletePlaceHolder(&cs, &ph);
        if (!keep) for (const auto& c : added) ncmContentStorageDelete(&cs, &c);
        ncmContentStorageClose(&cs);
    }
    bool fail(const char* why) { error = why; return false; }

    bool start(const std::string& file) {
        name = file;
        stream.onTable = [this](const std::vector<PfsFile>& files) {
            u64 total = 0;
            for (const auto& f : files) {
                total += f.size;
                std::string ext = f.name.size() > 4 ? f.name.substr(f.name.size() - 4) : "";
                if (isTicketFile(f.name) && f.size > TICKET_FILE_MAX) return fail("The ticket is damaged.");
                if (ext == ".ncz") return fail("Copy compressed packages to shelf/inbox instead.");
            }
            s64 free = 0;
            u64 reserve = installTarget == NcmStorageId_BuiltInUser ? 512ULL << 20 : 0;
            if (R_FAILED(nsGetFreeSpaceSize(installTarget, &free)) || (u64)free < total + reserve)
                return fail("Not enough free space there.");
            return true;
        };
        stream.onData = [this](const PfsFile& f, uint64_t at, const uint8_t* data, size_t n) {
            if (isTicketFile(f.name)) {
                std::vector<u8>& file = tickets[f.name];
                file.insert(file.end(), data, data + n);
                return true;
            }
            if (f.name.size() < 36 || f.name.substr(f.name.size() - 4) != ".nca") return true;
            if (at == 0) {
                for (int i = 0; i < 16; i++) {
                    unsigned v;
                    if (sscanf(f.name.c_str() + i * 2, "%2x", &v) != 1) return fail("Bad content file name.");
                    id.c[i] = v;
                }
                if (R_FAILED(ncmContentStorageHas(&cs, &has, &id))) return fail("Cannot query the storage.");
                if (!has) {
                    if (R_FAILED(ncmContentStorageGeneratePlaceHolderId(&cs, &ph))
                        || R_FAILED(ncmContentStorageCreatePlaceHolder(&cs, &id, &ph, f.size)))
                        return fail("Cannot create a placeholder.");
                    writing = true;
                    sha256ContextCreate(&sha);
                }
            }
            if (has) return true;
            if (R_FAILED(ncmContentStorageWritePlaceHolder(&cs, &ph, at, data, n))) return fail("Writing failed.");
            sha256ContextUpdate(&sha, data, n);
            staged += n;
            if (at + n < f.size) return true;
            u8 hash[32];
            sha256ContextGetHash(&sha, hash);
            if (memcmp(hash, id.c, 16)) return fail("Hash mismatch: the NSP is damaged or modified.");
            Result rc = ncmContentStorageRegister(&cs, &id, &ph);
            if (R_FAILED(rc)) {
                bool there = false, partial = false;
                ncmContentStorageHas(&cs, &there, &id);
                ncmContentStorageHasPlaceHolder(&cs, &partial, &ph);
                char text[96];  // code first, so it is never cut off on screen
                snprintf(text, sizeof text, "0x%x registering (content %d, placeholder %d, file %d)",
                         rc, there, partial, (int)added.size() + 1);
                error = text;
                return false;
            }
            writing = false;
            added.push_back(id);
            return true;
        };
        return R_SUCCEEDED(ncmOpenContentStorage(&cs, installTarget));
    }
};

static Mutex stageLock;
static std::deque<std::unique_ptr<Stage>> arrived;  // complete packages for the main thread to register
static std::deque<std::string> stageErrors;

struct InstallStorage final : haze::FileSystemProxyImpl {
    std::unique_ptr<Stage> stage;
    std::string current;  // path of the file the computer is sending

    static Result no() { return MAKERESULT(Module_Libnx, LibnxError_BadInput); }
    static bool isRoot(const char* p) { const char* c = strchr(p, ':'); return !c || !c[1] || !strcmp(c + 1, "/"); }

    const char* GetName() const override { return "shelfinstall:"; }
    const char* GetDisplayName() const override { return "Install (NSP only)"; }
    Result GetTotalSpace(const char*, s64* out) override { return nsGetTotalSpaceSize(installTarget, out); }
    Result GetFreeSpace(const char*, s64* out) override { return nsGetFreeSpaceSize(installTarget, out); }
    Result GetEntryType(const char* p, FsDirEntryType* out) override {
        if (isRoot(p)) { *out = FsDirEntryType_Dir; return 0; }
        *out = FsDirEntryType_File;
        return current == p ? 0 : no();
    }
    Result CreateFile(const char* p, s64, u32) override { current = p; stage.reset(); return 0; }
    Result OpenFile(const char* p, u32 mode, FsFile*) override {
        if (!(mode & FsOpenMode_Write)) return 0;
        stage = std::make_unique<Stage>();
        std::string path = p;
        return stage->start(path.substr(path.rfind('/') + 1)) ? 0 : no();
    }
    Result WriteFile(FsFile*, s64 off, const void* buf, u64 size, u32) override {
        if (!stage || (u64)off != stage->received || !stage->error.empty()) return no();
        stage->received += size;
        if (stage->stream.feed((const u8*)buf, size)) return 0;
        if (stage->error.empty()) stage->error = "This is not a readable NSP.";
        return no();
    }
    void CloseFile(FsFile*) override {
        if (!stage) return;
        if (stage->error.empty() && !stage->stream.done()) stage->error = "The transfer was incomplete.";
        mutexLock(&stageLock);
        if (stage->error.empty()) arrived.push_back(std::move(stage));
        else stageErrors.push_back(stage->name + ": " + stage->error);
        mutexUnlock(&stageLock);
        stage.reset();  // removes what a failed package had written
    }
    Result SetFileSize(FsFile*, s64) override { return 0; }
    Result GetFileSize(FsFile*, s64* out) override { *out = stage ? stage->received : 0; return 0; }
    Result ReadFile(FsFile*, s64, void*, u64, u32, u64*) override { return no(); }
    Result DeleteFile(const char*) override { current.clear(); return 0; }
    Result RenameFile(const char*, const char*) override { return no(); }
    Result CreateDirectory(const char*) override { return no(); }
    Result DeleteDirectoryRecursively(const char*) override { return no(); }
    Result RenameDirectory(const char*, const char*) override { return no(); }
    Result OpenDirectory(const char*, u32, FsDir*) override { return 0; }
    Result ReadDirectory(FsDir*, s64* count, size_t, FsDirectoryEntry*) override { *count = 0; return 0; }
    Result GetDirectoryEntryCount(FsDir*, s64* out) override { *out = 0; return 0; }
    void CloseDirectory(FsDir*) override {}
};

// Main thread: the contents are in place, so the normal installer only has to register them.
static std::string finishStage(Stage& s) {
    NcmContentMetaDatabase db;
    if (R_FAILED(ncmOpenContentMetaDatabase(&db, installTarget))) return "Cannot open the database.";
    std::vector<const PfsFile*> metas = metaFiles(s.stream.files);
    std::string status = metas.size() != 1 ? "Copy packages with several titles to shelf/inbox instead."
                       : installNsp(nullptr, s.stream.files, s.cs, db, s.added, *metas[0], s.staged, s.tickets);
    ncmContentMetaDatabaseClose(&db);
    s.keep = status.empty();  // otherwise the destructor removes the contents
    return status.empty() ? "Installed." : status;
}
