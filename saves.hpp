#pragma once
// Save backup. Saves are mounted read-only. Included by main.cpp after apps.hpp.
#include <ctime>
#include "copy.hpp"
#include "dbi.hpp"

struct Save { u64 id; AccountUid uid; std::string user, game; u8 type; u64 saveId; };

static FsSaveDataAttribute attrOf(const Save& s) {
    FsSaveDataAttribute attr = {};
    attr.application_id = s.id;
    attr.uid = s.uid;
    attr.save_data_type = s.type;
    return attr;
}

static bool mountSave(const Save& s, bool readOnly) {
    FsFileSystem fs;
    FsSaveDataAttribute attr = attrOf(s);
    Result rc = readOnly ? fsOpenReadOnlySaveDataFileSystem(&fs, FsSaveDataSpaceId_User, &attr)
                         : fsOpenSaveDataFileSystem(&fs, FsSaveDataSpaceId_User, &attr);
    if (R_FAILED(rc)) return false;
    if (fsdevMountDevice("save", fs) >= 0) return true;
    fsFsClose(&fs);
    return false;
}

static std::string userName(AccountUid uid) {
    AccountProfile profile;
    AccountProfileBase base = {};
    if (R_FAILED(accountGetProfile(&profile, uid))) return "Unknown user";
    Result rc = accountProfileGet(&profile, NULL, &base);
    accountProfileClose(&profile);
    if (R_FAILED(rc)) return "Unknown user";
    return std::string(base.nickname, strnlen(base.nickname, sizeof base.nickname));
}

static std::string gameName(u64 id) {
    u64 got = 0;
    NacpLanguageEntry* lang = nullptr;
    if (R_SUCCEEDED(nsGetApplicationControlData(NsApplicationControlSource_Storage, id, &control, sizeof control, &got))
        && R_SUCCEEDED(nsGetApplicationDesiredLanguage(&control.nacp, &lang)) && lang)
        return lang->name;
    char hex[17];
    snprintf(hex, sizeof hex, "%016lX", id);
    return hex;
}

static std::string backupSave(const Save& s) {
    if (!mountSave(s, true))
        return "Could not open the save. Close the game and try again.";

    char id[17], stamp[32];
    snprintf(id, sizeof id, "%016lX", s.id);
    time_t now = time(NULL);
    strftime(stamp, sizeof stamp, "%Y-%m-%d_%H-%M-%S", localtime(&now));

    std::string dir = "sdmc:/shelf";
    mkdir(dir.c_str(), 0777);
    dir += "/saves";
    mkdir(dir.c_str(), 0777);
    dir += "/" + asciiName(safeName(s.game)) + " [" + id + "]";
    mkdir(dir.c_str(), 0777);
    dir += "/" + std::string(stamp) + " " + asciiName(safeName(s.user));
    std::string partial = dir + ".partial";

    // Only a fully copied backup loses the .partial suffix.
    bool ok = mkdir(partial.c_str(), 0777) == 0 && copyTree("save:/", partial + "/");
    std::string error = ok ? "" : strerror(errno);
    // Some SD cards leave non-English names out of folder listings, and a restore would then drop those files.
    if (ok && treeSize(partial) != treeSize("save:/")) ok = false, error = "the SD card hides some file names";
    if (ok && rename(partial.c_str(), dir.c_str())) ok = false, error = strerror(errno);
    fsdevUnmountDevice("save");
    return ok ? "Backed up to " + dir.substr(5) : "Backup FAILED (" + error + "). Do not rely on it.";
}

static const std::string SAVES_DIR = "sdmc:/shelf/saves/";

static std::vector<std::string> folders(const std::string& path) {
    std::vector<std::string> out;
    if (DIR* d = opendir(path.c_str())) {
        while (dirent* e = readdir(d))
            if (e->d_type == DT_DIR && e->d_name[0] != '.') out.push_back(e->d_name);
        closedir(d);
    }
    return out;
}

// Finished backups of one title, newest first, as paths relative to SAVES_DIR.
static std::vector<std::string> shelfBackups(const Save& s) {
    char tag[20];
    snprintf(tag, sizeof tag, "[%016lX]", s.id);
    std::vector<std::string> out, games = folders(SAVES_DIR);
    // Before 0.28 the folder kept accents. A card that does not list it can still open it by name.
    std::string old = safeName(s.game) + " " + tag;
    if (std::find(games.begin(), games.end(), old) == games.end()) games.push_back(old);
    for (const auto& game : games) {
        if (game.size() < 18 || game.compare(game.size() - 18, 18, tag)) continue;
        for (const auto& b : folders(SAVES_DIR + game))
            if (b.size() < 8 || b.compare(b.size() - 8, 8, ".partial")) out.push_back(game + "/" + b);
    }
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {
        return a.substr(a.find('/')) > b.substr(b.find('/'));  // names start with the date
    });
    return out;
}

// Full paths: Shelf's own backups first, then DBI's zip files.
static std::vector<std::string> findBackups(const Save& s) {
    std::vector<std::string> out;
    for (const auto& b : shelfBackups(s)) out.push_back(SAVES_DIR + b + "/");
    std::vector<std::string> zips;
    findZips(dbiSavesFolder(), 3, zips);
    std::sort(zips.rbegin(), zips.rend());
    for (const auto& z : zips)
        if (backupTitle(z) == s.id) out.push_back(z);
    return out;
}

static std::string backupLabel(const std::string& path) {
    bool zip = hasExt(path, ".zip");
    size_t end = zip ? path.size() : path.size() - 1;
    std::string name = path.substr(path.rfind('/', end - 1) + 1, end - path.rfind('/', end - 1) - 1);
    return zip ? "DBI  " + name : name;
}

// Shows the backups and asks for confirmation. Empty result means cancelled.
static std::string pickBackup(PadState& pad, const Save& s) {
    std::vector<std::string> list = findBackups(s);
    int sel = 0, count = list.size();
    bool confirm = false;
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = padGetButtonsDown(&pad);
        if (confirm) {
            if (k & HidNpadButton_X) return list[sel];
            if (k & HidNpadButton_B) confirm = false;
        } else {
            if (k & (HidNpadButton_B | HidNpadButton_Plus)) break;
            int step = (k & HidNpadButton_AnyDown) ? 1 : (k & HidNpadButton_AnyUp) ? -1 : 0;
            if (count && step) sel = (sel + step + count) % count;
            if (count && (k & HidNpadButton_A)) confirm = true;
        }
        frame("Restore: " + s.game);
        int top = sel / ROWS * ROWS;
        for (int i = top; i < count && i < top + ROWS; i++)
            row(7 + i - top, backupLabel(list[i]), "", i == sel);
        if (!count) { at(7, 4); printf("No backups for this game yet."); }
        at(42, 4); printf("A - restore, B - cancel");
        if (confirm) {
            const std::string lines[] = {"", "Overwrite the save of", s.user + "?", "",
                                         "It is backed up first.", "", "X - overwrite    B - cancel", ""};
            for (int i = 0; i < 8; i++) { at(18 + i, 20); printf(POPUP "  %-38.38s", lines[i].c_str()); fputs(NORMAL, stdout); }
        }
        consoleUpdate(NULL);
    }
    return "";
}

// Nothing reaches the save until the single commit at the end, so a failure leaves it as it was.
// A zip is unpacked straight into the save: the SD card can leave names out of listings, so a copy there loses files.
// shortcut: a save bigger than its journal fails to restore, commit in chunks if users hit that.
static bool isEmptyDir(const std::string& path) {
    DIR* d = opendir(path.c_str());
    bool empty = !d || !readdir(d);
    if (d) closedir(d);
    return empty;
}

static std::string restoreSave(const Save& s, const std::string& from) {
    bool zip = hasExt(from, ".zip");
    if (!zip && isEmptyDir(from)) return "That backup is empty or unreadable. Nothing was changed.";

    std::string safety = backupSave(s);
    if (safety.rfind("Backed up", 0) != 0) return "Could not back up the current save. Nothing was changed.";

    if (!mountSave(s, false))
        return "Could not open the save. Close the game and try again.";
    std::string error;
    if (!removeContents("save:/")) error = strerror(errno);
    else if (zip) error = extractArchive(from, "save:/", ".dbi_");
    else if (!copyTree(from, "save:/")) error = strerror(errno);
    if (error.empty() && isEmptyDir("save:/")) error = "That backup is empty.";
    if (error.empty() && R_FAILED(fsdevCommitDevice("save"))) error = "Could not commit.";
    fsdevUnmountDevice("save");  // discards anything not committed
    return error.empty() ? "Restored. The previous save is in /shelf/saves/."
                         : "Restore FAILED (" + error + "). The save was not committed.";
}

// Account, device and BCAT saves. The account service must be open.
static Result listSaves(std::vector<Save>& saves) {
    FsSaveDataInfoReader reader;
    Result rc = fsOpenSaveDataInfoReader(&reader, FsSaveDataSpaceId_User);
    if (R_SUCCEEDED(rc)) {
        FsSaveDataInfo info[32];
        s64 n = 0;
        while (R_SUCCEEDED(rc = fsSaveDataInfoReaderRead(&reader, info, 32, &n)) && n > 0)
            for (int i = 0; i < n; i++) {
                u8 type = info[i].save_data_type;
                if (type != FsSaveDataType_Account && type != FsSaveDataType_Device && type != FsSaveDataType_Bcat) continue;
                std::string who = type == FsSaveDataType_Account ? userName(info[i].uid)
                                : type == FsSaveDataType_Device ? "(device)" : "(BCAT)";
                saves.push_back({info[i].application_id, info[i].uid, who, gameName(info[i].application_id),
                                 type, info[i].save_data_id});
            }
        fsSaveDataInfoReaderClose(&reader);
    }
    return rc;
}

// Delete or enlarge one save. Returns the status line.
static std::string saveActions(PadState& pad, std::vector<Save>& saves, int sel) {
    const Save s = saves[sel];
    int pick = popupMenu(pad, {"Back up, then delete", "Make the save 4 MB bigger"});
    if (pick == 0) {
        if (!askYes(pad, "Delete this save of " + s.user + "?", s.game.substr(0, 50))) return "";
        std::string backup = backupSave(s);
        if (backup.rfind("Backed up", 0) != 0) return "Could not back it up, so nothing was deleted.";
        FsSaveDataAttribute attr = attrOf(s);
        if (R_FAILED(fsDeleteSaveDataFileSystemBySaveDataAttribute(FsSaveDataSpaceId_User, &attr)))
            return "Could not delete it. Close the game first.";
        saves.erase(saves.begin() + sel);
        return "Deleted. A copy is in /shelf/saves/.";
    }
    if (pick == 1) {
        FsSaveDataExtraData extra = {};
        if (R_FAILED(fsReadSaveDataFileSystemExtraDataBySaveDataSpaceId(&extra, sizeof extra, FsSaveDataSpaceId_User, s.saveId)))
            return "Cannot read its size.";
        if (R_FAILED(fsExtendSaveDataFileSystem(FsSaveDataSpaceId_User, s.saveId, extra.data_size + (4 << 20), extra.journal_size)))
            return "Could not enlarge it.";
        return "Now " + formatSize(extra.data_size + (4 << 20)) + ".";
    }
    return "";
}

// Returns false when the user asked to quit the app.
static bool runSaves(PadState& pad) {
    frame("Save backup");
    at(7, 4); printf("Looking for saves...");
    consoleUpdate(NULL);

    std::string status;
    std::vector<Save> saves;
    bool accounts = R_SUCCEEDED(accountInitialize(AccountServiceType_Application));
    Result rc = listSaves(saves);
    if (R_FAILED(rc)) status = "Could not read the full save list.";
    std::sort(saves.begin(), saves.end(), [](const Save& a, const Save& b) {
        return a.user != b.user ? a.user < b.user : a.game < b.game;
    });

    int sel = 0;
    bool quit = false;
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = padGetButtonsDown(&pad);
        if (k & HidNpadButton_Plus) { quit = true; break; }
        if (k & HidNpadButton_B) break;
        int count = saves.size();
        int step = (k & HidNpadButton_AnyDown) ? 1 : (k & HidNpadButton_AnyUp) ? -1 : 0;
        if (count && step) { sel = (sel + step + count) % count; status.clear(); }
        bool start = count && (k & HidNpadButton_A);
        if (start) status = "Backing up, do not close the app...";
        std::string from;
        if (count && (k & HidNpadButton_Y)) from = pickBackup(pad, saves[sel]);
        if (!from.empty()) { start = true; status = "Restoring, do not close the app..."; }
        if (count && (k & HidNpadButton_X)) {
            status = saveActions(pad, saves, sel);
            count = saves.size();
            sel = std::max(0, std::min(sel, count - 1));
        }

        for (int pass = 0; pass < (start ? 2 : 1); pass++) {
            if (pass) {
                appletLockExit();  // do not let HOME close the app mid-write
                status = from.empty() ? backupSave(saves[sel]) : restoreSave(saves[sel], from);
                appletUnlockExit();
            }
            frame("Save backup (" + std::to_string(count) + " found)");
            int top = sel / ROWS * ROWS;
            for (int i = top; i < count && i < top + ROWS; i++) {
                char left[128];
                snprintf(left, sizeof left, "%-12.12s  %.58s", saves[i].user.c_str(), saves[i].game.c_str());
                row(7 + i - top, left, "", i == sel);
            }
            at(40, 4); printf("%.74s", status.c_str());
            if (status.size() > 74) { at(41, 4); printf("%.74s", status.c_str() + 74); }
            at(42, 4); printf("A - back up, Y - restore, X - delete or enlarge, B - back, (+) - exit");
            consoleUpdate(NULL);
        }
    }
    if (accounts) accountExit();
    return !quit;
}
