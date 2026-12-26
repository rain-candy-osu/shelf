#pragma once
// USB (MTP) access to the SD card through libhaze. Included by main.cpp after frame().
#include <deque>
#include <memory>
#include "haze.h"
#include "usbsaves.hpp"
#include "usbinstall.hpp"

// fs services read a full FS_MAX_PATH buffer, so copy every path into one.
struct FsPath {
    char s[FS_MAX_PATH] = {};
    FsPath(const char* p) {
        if (const char* drive = strchr(p, ':')) p = drive + 1;  // other drives are "/name:/path"
        snprintf(s, sizeof s, "%s", *p ? p : "/");
    }
};

struct SdStorage : haze::FileSystemProxyImpl {
    FsFileSystem* fs = fsdevGetDeviceFileSystem("sdmc");
    const char* GetName() const override { return ""; }
    const char* GetDisplayName() const override { return "SD Card"; }
    Result GetTotalSpace(const char* p, s64* out) override { return fsFsGetTotalSpace(fs, FsPath(p).s, out); }
    Result GetFreeSpace(const char* p, s64* out) override { return fsFsGetFreeSpace(fs, FsPath(p).s, out); }
    Result GetEntryType(const char* p, FsDirEntryType* out) override { return fsFsGetEntryType(fs, FsPath(p).s, out); }
    Result CreateFile(const char* p, s64 size, u32 opt) override { return fsFsCreateFile(fs, FsPath(p).s, size, opt); }
    Result DeleteFile(const char* p) override { return fsFsDeleteFile(fs, FsPath(p).s); }
    Result RenameFile(const char* a, const char* b) override { return fsFsRenameFile(fs, FsPath(a).s, FsPath(b).s); }
    Result OpenFile(const char* p, u32 mode, FsFile* out) override { return fsFsOpenFile(fs, FsPath(p).s, mode, out); }
    Result GetFileSize(FsFile* f, s64* out) override { return fsFileGetSize(f, out); }
    Result SetFileSize(FsFile* f, s64 size) override { return fsFileSetSize(f, size); }
    Result ReadFile(FsFile* f, s64 off, void* buf, u64 size, u32 opt, u64* got) override { return fsFileRead(f, off, buf, size, opt, got); }
    Result WriteFile(FsFile* f, s64 off, const void* buf, u64 size, u32 opt) override { return fsFileWrite(f, off, buf, size, opt); }
    void CloseFile(FsFile* f) override { fsFileClose(f); }
    Result CreateDirectory(const char* p) override { return fsFsCreateDirectory(fs, FsPath(p).s); }
    Result DeleteDirectoryRecursively(const char* p) override { return fsFsDeleteDirectoryRecursively(fs, FsPath(p).s); }
    Result RenameDirectory(const char* a, const char* b) override { return fsFsRenameDirectory(fs, FsPath(a).s, FsPath(b).s); }
    Result OpenDirectory(const char* p, u32 mode, FsDir* out) override { return fsFsOpenDirectory(fs, FsPath(p).s, mode, out); }
    Result ReadDirectory(FsDir* d, s64* count, size_t max, FsDirectoryEntry* buf) override { return fsDirRead(d, count, max, buf); }
    Result GetDirectoryEntryCount(FsDir* d, s64* out) override { return fsDirGetEntryCount(d, out); }
    void CloseDirectory(FsDir* d) override { fsDirClose(d); }
};

// One of the two album folders (SD or system memory), with every change refused.
struct AlbumStorage final : SdStorage {
    FsFileSystem album = {};
    const char *name, *label;
    AlbumStorage(FsImageDirectoryId id, const char* n, const char* l) : name(n), label(l) {
        fs = &album;
        fsOpenImageDirectoryFileSystem(&album, id);
    }
    ~AlbumStorage() { fsFsClose(&album); }
    const char* GetName() const override { return name; }
    const char* GetDisplayName() const override { return label; }
    static Result no() { return MAKERESULT(Module_Libnx, LibnxError_BadInput); }
    Result OpenFile(const char* p, u32 mode, FsFile* out) override {
        return mode & FsOpenMode_Write ? no() : SdStorage::OpenFile(p, mode, out);
    }
    Result CreateFile(const char*, s64, u32) override { return no(); }
    Result DeleteFile(const char*) override { return no(); }
    Result RenameFile(const char*, const char*) override { return no(); }
    Result SetFileSize(FsFile*, s64) override { return no(); }
    Result WriteFile(FsFile*, s64, const void*, u64, u32) override { return no(); }
    Result CreateDirectory(const char*) override { return no(); }
    Result DeleteDirectoryRecursively(const char*) override { return no(); }
    Result RenameDirectory(const char*, const char*) override { return no(); }
};

// Written by the libhaze thread, read by the screen.
static Mutex usbLock;
static std::deque<std::string> usbLog;
static std::string usbProgress;
static std::deque<std::string> usbInbox;  // finished uploads waiting to be installed
static const char INBOX[] = "/shelf/inbox/";

static bool isPackage(const std::string& path) {
    if (path.size() < 4 || strncasecmp(path.c_str(), INBOX, sizeof INBOX - 1)) return false;
    const char* ext = path.c_str() + path.size() - 4;
    return !strcasecmp(ext, ".nsp") || !strcasecmp(ext, ".nsz");
}

static void usbEvent(const haze::CallbackData* e) {
    std::string line;
    mutexLock(&usbLock);
    switch (e->type) {
        case haze::CallbackType_OpenSession:  line = "Computer connected"; break;
        case haze::CallbackType_CloseSession: line = "Computer disconnected"; break;
        case haze::CallbackType_WriteBegin:   line = std::string("Receiving ") + e->file.filename; break;
        case haze::CallbackType_ReadBegin:    line = std::string("Sending ") + e->file.filename; break;
        case haze::CallbackType_DeleteFile:
        case haze::CallbackType_DeleteFolder: line = std::string("Deleted ") + e->file.filename; break;
        case haze::CallbackType_WriteProgress:
        case haze::CallbackType_ReadProgress:
            usbProgress = formatSize(e->progress.offset) + " of " + formatSize(e->progress.size);
            break;
        case haze::CallbackType_WriteEnd:
            if (settings[USB_INBOX].value && isPackage(e->file.filename)) usbInbox.push_back(e->file.filename);
            usbProgress.clear();
            break;
        case haze::CallbackType_ReadEnd:      usbProgress.clear(); break;
        default: break;
    }
    if (!line.empty()) {
        usbLog.push_back(line);
        if (usbLog.size() > 30) usbLog.pop_front();
    }
    mutexUnlock(&usbLock);
}

// Returns false when the user asked to quit the app.
static bool runUsb(PadState& pad) {
    usbLog.clear();
    usbProgress.clear();
    usbInbox.clear();
    mkdir("sdmc:/shelf", 0777);
    mkdir("sdmc:/shelf/inbox", 0777);
    frame("USB file transfer");
    at(7, 4); printf("Preparing...");
    consoleUpdate(NULL);
    std::vector<Save> saves;
    if (R_SUCCEEDED(accountInitialize(AccountServiceType_Application))) {
        listSaves(saves);
        accountExit();
    }
    haze::FsEntries storages;
    if (settings[USB_SAVES].value) storages.push_back(std::make_shared<SavesStorage>(saves));
    if (settings[USB_ALBUM].value) {
        storages.push_back(std::make_shared<AlbumStorage>(FsImageDirectoryId_Sd, "albumsd:", "Album SD (read-only)"));
        storages.push_back(std::make_shared<AlbumStorage>(FsImageDirectoryId_Nand, "albumnand:", "Album NAND (read-only)"));
    }
    if (settings[USB_SD].value || storages.empty()) storages.insert(storages.begin(), std::make_shared<SdStorage>());
    ncmInitialize();
    defaultTarget();
    arrived.clear();
    stageErrors.clear();
    if (settings[USB_INBOX].value) storages.push_back(std::make_shared<InstallStorage>());
    bool dark = settings[USB_SCREEN].value && R_SUCCEEDED(lblInitialize());
    if (dark) lblSwitchBacklightOff(0);
    appletLockExit();  // finish cleanup even if closed from the HOME menu
    bool started = haze::Initialize(usbEvent, 0x2C, 2, storages);
    appletSetMediaPlaybackState(true);  // no auto-sleep during transfers

    bool quit = false;
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = padGetButtonsDown(&pad);
        if (k & HidNpadButton_Plus) { quit = true; break; }
        if (k && dark) lblSwitchBacklightOn(0);  // any button wakes the screen
        if (k & HidNpadButton_B) break;

        std::string next;
        mutexLock(&usbLock);
        if (!usbInbox.empty()) { next = usbInbox.front(); usbInbox.pop_front(); }
        mutexUnlock(&usbLock);
        if (!next.empty()) {
            defaultTarget();
            std::string result = installFile("sdmc:" + next);
            // Keep the file if it failed, so it can be looked at or retried.
            if (result == "Installed." && settings[USB_CLEAN].value) unlink(("sdmc:" + next).c_str());
            mutexLock(&usbLock);
            usbLog.push_back(next.substr(next.rfind('/') + 1) + ": " + result);
            mutexUnlock(&usbLock);
        }

        std::unique_ptr<Stage> package;
        mutexLock(&stageLock);
        if (!arrived.empty()) { package = std::move(arrived.front()); arrived.pop_front(); }
        std::deque<std::string> errors;
        errors.swap(stageErrors);
        mutexUnlock(&stageLock);
        std::string result = package ? package->name + ": " + finishStage(*package) : "";
        package.reset();
        mutexLock(&usbLock);
        usbLog.insert(usbLog.end(), errors.begin(), errors.end());
        for (const auto& e : errors) {  // keep failures, the screen list is temporary
            if (FILE* f = fopen("sdmc:/shelf/usb.log", "a")) { fprintf(f, "%s\n", e.c_str()); fclose(f); }
        }
        if (!result.empty()) usbLog.push_back(result);
        while (usbLog.size() > 28) usbLog.pop_front();
        mutexUnlock(&usbLock);

        frame("USB file transfer");
        at(7, 4); printf("%s", started ? "Ready. Connect the console to your computer with USB."
                                       : "Could not start USB transfer.");
        mutexLock(&usbLock);
        at(8, 4); if (settings[USB_INBOX].value) printf("To install, copy an NSP or NSZ into shelf/inbox on the SD card.");
        int row = 10;
        for (const auto& l : usbLog) { at(row++, 4); printf("%.74s", l.c_str()); }
        at(40, 4); printf("%s", usbProgress.c_str());
        mutexUnlock(&usbLock);
        at(42, 4); printf("B - stop and go back, (+) - exit");
        consoleUpdate(NULL);
    }

    if (started) haze::Exit();
    storages.clear();  // removes a half-received package
    arrived.clear();
    ncmExit();
    if (dark) { lblSwitchBacklightOn(0); lblExit(); }
    appletSetMediaPlaybackState(false);
    appletUnlockExit();
    return !quit;
}
