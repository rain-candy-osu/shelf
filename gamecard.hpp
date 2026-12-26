#pragma once
// The inserted game card, seen as an NSP of its secure partition so it installs and dumps like any package.
// Included by main.cpp after dump.hpp.

struct CardView {
    FsFileSystem fs = {};
    FsFile file = {};
    std::vector<std::pair<std::string, uint64_t>> files;
    std::string head;
    u64 size = 0;
    int open = -1;
    ~CardView() {
        if (open >= 0) fsFileClose(&file);
        fsFsClose(&fs);
    }

    bool mount() {
        FsDeviceOperator op;
        FsGameCardHandle card;
        bool inserted = false;
        if (R_FAILED(fsOpenDeviceOperator(&op))) return false;
        bool ok = R_SUCCEEDED(fsDeviceOperatorIsGameCardInserted(&op, &inserted)) && inserted
               && R_SUCCEEDED(fsDeviceOperatorGetGameCardHandle(&op, &card));
        fsDeviceOperatorClose(&op);
        if (!ok || R_FAILED(fsOpenGameCardFileSystem(&fs, &card, FsGameCardPartition_Secure))) return false;
        FsDir dir;
        static char root[FS_MAX_PATH] = "/";
        if (R_FAILED(fsFsOpenDirectory(&fs, root, FsDirOpenMode_ReadFiles, &dir))) return false;
        static FsDirectoryEntry entry;
        s64 n = 0;
        while (R_SUCCEEDED(fsDirRead(&dir, &n, 1, &entry)) && n == 1) files.push_back({entry.name, (u64)entry.file_size});
        fsDirClose(&dir);
        head = pfs0Header(files);
        size = head.size();
        for (const auto& f : files) size += f.second;
        return !files.empty();
    }

    bool read(u64 offset, void* out, size_t n) {
        u8* to = (u8*)out;
        if (offset < head.size()) {
            size_t part = std::min<u64>(n, head.size() - offset);
            memcpy(to, head.data() + offset, part);
            to += part, offset += part, n -= part;
        }
        u64 start = head.size();
        for (int i = 0; n && i < (int)files.size(); start += files[i++].second) {
            if (offset >= start + files[i].second) continue;
            if (open != i) {
                if (open >= 0) fsFileClose(&file);
                open = -1;
                static char path[FS_MAX_PATH];
                snprintf(path, sizeof path, "/%s", files[i].first.c_str());
                if (R_FAILED(fsFsOpenFile(&fs, path, FsOpenMode_Read, &file))) return false;
                open = i;
            }
            size_t part = std::min<u64>(n, start + files[i].second - offset);
            u64 got = 0;
            if (R_FAILED(fsFileRead(&file, offset - start, to, part, FsReadOption_None, &got)) || got != part) return false;
            to += part, offset += part, n -= part;
        }
        return !n;
    }
};

// Returns false when the user asked to quit the app.
static bool runCard(PadState& pad) {
    CardView card;
    if (!card.mount()) {
        showNotice(pad, "No readable game card.", "Insert a card and try again.");
        return true;
    }
    int sel = 0;
    std::string status;
    defaultTarget();
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = padGetButtonsDown(&pad);
        if (k & HidNpadButton_Plus) return false;
        if (k & HidNpadButton_B) break;
        if (k & (HidNpadButton_AnyDown | HidNpadButton_AnyUp)) sel = !sel;
        if (k & HidNpadButton_A) {
            auto read = [&card](uint64_t at, void* out, size_t n) { return card.read(at, out, n); };
            if (sel == 0) {
                appletLockExit();
                appletSetMediaPlaybackState(true);
                status = installStream(openRange(card.size, read));
                appletSetMediaPlaybackState(false);
                appletUnlockExit();
            } else {
                std::string name = "Game card";
                for (const auto& f : card.files)
                    if (f.first.size() > 4 && !f.first.compare(f.first.size() - 4, 4, ".tik")) name += " " + f.first.substr(0, 16);
                status = saveStream(dumpsFolder() + name + ".nsp", card.size, read);
                if (status.empty()) status = "Dumped to " + dumpsFolder().substr(5);
            }
        }
        frame("Game card");
        row(7, "Install", formatSize(card.size), sel == 0);
        row(8, "Dump to SD as NSP", "", sel == 1);
        pickTarget(k, 10);
        at(40, 4); printf("%.74s", status.c_str());
        at(42, 4); printf("A - start, left / right - destination, B - back");
        consoleUpdate(NULL);
    }
    return true;
}
