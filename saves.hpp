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
    return knownName(id);
}

static const std::string BACKED_UP = "Backed up to ";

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
    // Two users can end up with the same name here, within the same second.
    struct stat st;
    while (!stat(dir.c_str(), &st) || !stat((dir + ".partial").c_str(), &st)) dir += " (2)";
    std::string partial = dir + ".partial";

    // Only a fully copied backup loses the .partial suffix.
    bool ok = mkdir(partial.c_str(), 0777) == 0 && copyTree("save:/", partial + "/");
    std::string error = ok ? "" : strerror(errno);
    // Some SD cards leave non-English names out of folder listings, and a restore would then drop those files.
    if (ok && treeSize(partial) != treeSize("save:/")) ok = false, error = "the SD card hides some file names";
    if (ok && rename(partial.c_str(), dir.c_str())) ok = false, error = strerror(errno);
    fsdevUnmountDevice("save");
    if (!ok) {
        s64 free = 0;
        if (R_SUCCEEDED(nsGetFreeSpaceSize(NcmStorageId_SdCard, &free)) && free < 1 << 20) error = "the SD card is full";
        removeContents(partial + "/");
        rmdir(partial.c_str());
    }
    return ok ? BACKED_UP + dir.substr(5) : "Backup FAILED (" + error + ").";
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
        u64 k = buttonsDown(pad);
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
        if (!count) { at(7, 4); say("No backups for this game yet."); }
        at(42, 4); say("A - restore, B - cancel");
        if (confirm) {
            box(18, 20, 40, {tr("Overwrite the save of"), tr(s.user + "?"), "", tr("It is backed up first."), "", tr("X - overwrite    B - cancel")});
        }
        consoleUpdate(NULL);
    }
    return "";
}

static bool isEmptyDir(const std::string& path) {
    DIR* d = opendir(path.c_str());
    bool empty = !d || !readdir(d);
    if (d) closedir(d);
    return empty;
}

static bool commitSave() { return R_SUCCEEDED(fsdevCommitDevice("save")); }

// Replaces what is in the save. With piece 0 there is one commit at the end, so a failure leaves the save as it was.
// Otherwise it commits about every `piece` bytes, and a failure can leave the save half written.
// A zip is unpacked straight into the save: the SD card can leave names out of listings, so a copy there loses files.
static std::string writeSave(const Save& s, const std::string& from, u64 piece) {
    if (!mountSave(s, false)) return "Could not open the save. Close the game and try again.";
    std::string error;
    if (!removeContents("save:/")) error = strerror(errno);
    else if (piece && !commitSave()) error = "Could not commit.";
    if (error.empty()) {
        commitNow = piece ? commitSave : nullptr;
        commitEvery = piece, uncommitted = 0;
        if (hasExt(from, ".zip")) error = extractArchive(from, "save:/", ".dbi_");
        else if (!copyTree(from, "save:/")) error = strerror(errno);
        commitNow = nullptr;
    }
    if (error.empty() && isEmptyDir("save:/")) error = "That backup is empty.";
    if (error.empty() && !commitSave()) error = "Could not commit.";
    fsdevUnmountDevice("save");  // discards anything not committed
    return error;
}

static std::string restoreSave(const Save& s, const std::string& from) {
    long long size = hasExt(from, ".zip") ? archiveSize(from) : isEmptyDir(from) ? -1 : treeSize(from);
    if (size < 0) return "That backup is empty or unreadable. Nothing was changed.";
    FsSaveDataExtraData extra = {};
    bool known = R_SUCCEEDED(fsReadSaveDataFileSystemExtraDataBySaveDataSpaceId(&extra, sizeof extra, FsSaveDataSpaceId_User, s.saveId));
    if (known && size > extra.data_size) return "That backup does not fit in the save. Press X and make the save bigger.";

    std::string safety = backupSave(s);
    if (safety.rfind(BACKED_UP, 0) != 0) return "Could not back up the current save. Nothing was changed.";
    safety = "sdmc:" + safety.substr(BACKED_UP.size()) + "/";

    std::string error = writeSave(s, from, 0);
    // One commit cannot hold more than the journal, so a big save has to go in pieces.
    u64 piece = extra.journal_size / 2;
    if (!error.empty() && known && size > (long long)piece) {
        error = writeSave(s, from, piece);
        if (!error.empty()) {
            bool back = isEmptyDir(safety) || writeSave(s, safety, piece).empty();
            return "Restore FAILED (" + error + (back ? "). The previous save was put back." : "). The old save is in /shelf/saves/.");
        }
    }
    return error.empty() ? "Restored. The previous save is in /shelf/saves/."
                         : "Restore FAILED (" + error + "). The save was not committed.";
}

// Hold B to cancel. Returns the status line.
static std::string backupAll(const std::vector<Save>& saves) {
    std::string failures, total = std::to_string(saves.size());
    size_t good = 0, tried = 0;
    copyTick = jobTick;
    for (const Save& s : saves) {
        jobStart("Backing up " + std::to_string(++tried) + " of " + total + ": " + s.game, 0);
        if (!jobTick(0)) break;  // shows the screen, also for a save without files
        if (backupSave(s).rfind(BACKED_UP, 0) == 0) good++;
        else if (job.cancelled) break;
        else failures += (failures.empty() ? "" : ", ") + s.game + " (" + s.user + ")";
    }
    copyTick = nullptr;
    if (job.cancelled) return "Cancelled after " + std::to_string(good) + " of " + total + " saves.";
    return std::to_string(good) + " of " + total + " saves backed up." + (failures.empty() ? "" : " Failed: " + failures);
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
        if (backup.rfind(BACKED_UP, 0) != 0) return "Could not back it up, so nothing was deleted.";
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
    at(7, 4); say("Looking for saves...");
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
        u64 k = buttonsDown(pad);
        if (k & HidNpadButton_Plus) { quit = true; break; }
        if (k & HidNpadButton_B) break;
        int count = saves.size();
        int step = (k & HidNpadButton_AnyDown) ? 1 : (k & HidNpadButton_AnyUp) ? -1 : 0;
        if (count && step) { sel = (sel + step + count) % count; status.clear(); }
        bool start = count && (k & HidNpadButton_A);
        if (start) status = "Backing up, do not close the app...";
        if (count && (k & HidNpadButton_L)) {
            appletLockExit();
            status = backupAll(saves);
            appletUnlockExit();
        }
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
                row(7 + i - top, column(tr(saves[i].user), 12) + "  " + saves[i].game, "", i == sel);
            }
            at(40, 4); say(status);
            std::string text = glyphs(tr(status));
            if (text.size() > 74) { at(41, 4); printf("%.74s", text.c_str() + 74); }
            at(42, 4); say("A back up  L back up all  Y restore  X delete/enlarge  B back  (+) exit");
            consoleUpdate(NULL);
        }
    }
    if (accounts) accountExit();
    return !quit;
}
