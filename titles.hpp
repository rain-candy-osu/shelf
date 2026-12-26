#pragma once
// Per-title actions, tickets, cleanup and the activity log. Included by main.cpp after verify.hpp.
#include "text.hpp"

// Removes one update or add-on and leaves the rest of the title alone.
static std::string deletePart(u64 app, u64 id, u8 type) {
    std::vector<Meta> now, rest;
    Meta gone = {};
    ncmInitialize();
    std::string status = "Cannot read what is installed.";
    if (readRecord(app, now)) {
        for (const Meta& m : now) {
            if (m.id == id && m.type == type) gone = m;
            else rest.push_back(m);
        }
        NcmContentStorage cs = {};
        NcmContentMetaDatabase db = {};
        if (!gone.id || (gone.storage != NcmStorageId_SdCard && gone.storage != NcmStorageId_BuiltInUser))
            status = "That part cannot be deleted.";
        else if (R_FAILED(ncmOpenContentStorage(&cs, (NcmStorageId)gone.storage))
                 || R_FAILED(ncmOpenContentMetaDatabase(&db, (NcmStorageId)gone.storage)))
            status = "Cannot open the storage.";
        else if (!writeRecord(app, rest, true)) {
            writeRecord(app, now, true);
            status = "Could not update the title record.";
        } else {
            removeOld(cs, db, gone);
            status = "Deleted.";
        }
        ncmContentStorageClose(&cs);
        ncmContentMetaDatabaseClose(&db);
    }
    ncmExit();
    return status;
}

// Atmosphere reads a per title language from its config.ini.
static std::string forceLanguage(PadState& pad, u64 app) {
    const char* names[] = {"Console language", "Japanese", "American English", "British English", "French", "German",
                           "Latin American Spanish", "Spanish", "Italian", "Dutch", "Brazilian Portuguese", "Russian",
                           "Korean", "Simplified Chinese", "Traditional Chinese"};
    const char* codes[] = {"", "ja", "en-US", "en-GB", "fr", "de", "es-419", "es", "it", "nl", "pt-BR", "ru", "ko", "zh-Hans", "zh-Hant"};
    int pick = popupMenu(pad, std::vector<std::string>(names, names + 15));
    if (pick < 0) return "";
    char dir[64];
    snprintf(dir, sizeof dir, "sdmc:/atmosphere/contents/%016lX", app);
    std::string path = std::string(dir) + "/config.ini", text;
    if (FILE* f = fopen(path.c_str(), "rb")) {
        text.resize(0x10000);
        text.resize(fread(&text[0], 1, text.size(), f));
        fclose(f);
    }
    std::string next = iniSet(text, "override_config", "override_language", codes[pick]);
    mkdir("sdmc:/atmosphere/contents", 0777);
    mkdir(dir, 0777);
    bool ok = next.empty() ? remove(path.c_str()) == 0 || errno == ENOENT : saveText(path, next);
    return ok ? "Language set. It applies at the next launch." : "Could not write the setting.";
}

static std::string playText(u64 app) {
    PdmPlayStatistics s = {};
    if (R_FAILED(pdmqryInitialize())) return "";
    Result rc = pdmqryQueryPlayStatisticsByApplicationId(app, false, &s);
    pdmqryExit();
    if (R_FAILED(rc)) return "Never played";
    u64 minutes = s.playtime / 60000000000ULL;
    return std::to_string(minutes / 60) + " h " + std::to_string(minutes % 60) + " min, "
         + std::to_string(s.total_launches) + " launches";
}

// The actions of the title's detail screen. `selected` is the highlighted part.
static std::string titleActions(PadState& pad, u64 app, const Part& selected) {
    int pick = popupMenu(pad, {"Launch", "Delete the selected part", "Force a language", "Reset required version",
                               "Dump the selected part to SD"});
    if (pick == 4) return dumpPart(app, selected);
    if (pick == 0) {
        Result rc = appletRequestLaunchApplication(app, NULL);
        char text[80];
        snprintf(text, sizeof text, "Could not launch (0x%x). Run Shelf over a game, not the album.", rc);
        return R_FAILED(rc) ? text : "Launching...";
    }
    if (pick == 1) {
        if (selected.type == NcmContentMetaType_Application) return "To delete the base game, use X: it takes everything.";
        if (!askYes(pad, "Delete " + selected.label + " v" + std::to_string(selected.version) + "?", "Save data is kept.")) return "";
        return deletePart(app, selected.id, selected.type);
    }
    if (pick == 2) return forceLanguage(pad, app);
    if (pick == 3) {
        if (R_FAILED(avmInitialize())) return "Cannot open the version service.";
        Result rc = avmPushLaunchVersion(app, 0);
        avmExit();
        return R_FAILED(rc) ? "Could not reset it." : "Required version reset.";
    }
    return "";
}

struct Ticket { FsRightsId id; bool personal; };

static bool listTickets(Service& es, std::vector<Ticket>& out) {
    for (int personal = 0; personal < 2; personal++) {
        s32 count = 0, got = 0;
        if (R_FAILED(serviceDispatchOut(&es, 9 + personal, count))) return false;
        if (count <= 0) continue;
        std::vector<FsRightsId> ids(count);
        if (R_FAILED(serviceDispatchOut(&es, 11 + personal, got,
                .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
                .buffers = { { ids.data(), ids.size() * sizeof(FsRightsId) } }))) return false;
        for (int i = 0; i < got; i++) out.push_back({ids[i], personal != 0});
    }
    return true;
}

static std::string rightsHex(const FsRightsId& id) {
    char out[33];
    for (int i = 0; i < 16; i++) snprintf(out + i * 2, 3, "%02x", id.c[i]);
    return out;
}

// Returns false when the user asked to quit the app.
static bool runTickets(PadState& pad) {
    Service es;
    if (R_FAILED(smGetService(&es, "es"))) return true;
    std::vector<Ticket> tickets;
    std::vector<std::string> names;
    auto reload = [&] {
        tickets.clear();
        names.clear();
        bool ok = listTickets(es, tickets);
        for (const Ticket& t : tickets) {
            u64 title = 0;
            for (int i = 0; i < 8; i++) title = title << 8 | t.id.c[i];
            names.push_back(gameName(title & ~0x1FFFULL));
        }
        return ok;
    };
    std::string status = reload() ? "" : "Could not list the tickets.";
    int sel = 0;
    bool quit = false;
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = padGetButtonsDown(&pad);
        if (k & HidNpadButton_Plus) { quit = true; break; }
        if (k & HidNpadButton_B) break;
        int count = tickets.size();
        if (count && (k & HidNpadButton_AnyDown)) sel = (sel + 1) % count;
        if (count && (k & HidNpadButton_AnyUp)) sel = (sel + count - 1) % count;
        if (count && (k & HidNpadButton_X)
            && askYes(pad, "Delete this ticket?", "The title may stop launching.")) {
            Result rc = serviceDispatch(&es, 3,
                .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
                .buffers = { { &tickets[sel].id, sizeof(FsRightsId) } });
            status = R_FAILED(rc) ? "Could not delete it." : "Deleted.";
            reload();
            sel = std::max(0, std::min(sel, (int)tickets.size() - 1));
            count = tickets.size();
        }
        frame("Tickets: " + std::to_string(count));
        int top = sel / ROWS * ROWS;
        for (int i = top; i < count && i < top + ROWS; i++)
            row(7 + i - top, names[i].substr(0, 40) + "  " + rightsHex(tickets[i].id).substr(0, 16),
                tickets[i].personal ? "personal" : "common", i == sel);
        at(40, 4); printf("%s", status.c_str());
        at(42, 4); printf("X - delete, B - back, (+) - exit");
        consoleUpdate(NULL);
    }
    serviceClose(&es);
    return !quit;
}

// Content files no installed title refers to, as the system itself sees it, and half-written placeholders.
static std::string cleanStorage(PadState& pad, NcmStorageId storage, const std::string& where) {
    NcmContentStorage cs = {};
    NcmContentMetaDatabase db = {};
    std::string status = where + ": cannot open the storage.";
    if (R_SUCCEEDED(ncmOpenContentStorage(&cs, storage)) && R_SUCCEEDED(ncmOpenContentMetaDatabase(&db, storage))) {
        std::vector<NcmContentId> orphans;
        NcmContentId ids[64];
        bool orphan[64];
        s32 n = 0, offset = 0, placeholders = 0;
        Result rc;
        while (R_SUCCEEDED(rc = ncmContentStorageListContentId(&cs, ids, 64, &n, offset)) && n > 0) {
            if (R_FAILED(rc = ncmContentMetaDatabaseLookupOrphanContent(&db, orphan, ids, n))) break;
            for (int i = 0; i < n; i++) if (orphan[i]) orphans.push_back(ids[i]);
            offset += n;
        }
        NcmPlaceHolderId ph[64];
        ncmContentStorageListPlaceHolder(&cs, ph, 64, &placeholders);
        // Copying the SD card on a computer can drop the archive bit, which leaves files the console cannot see.
        ncmContentStorageRepairInvalidFileAttribute(&cs);
        s64 bytes = 0;
        for (const auto& id : orphans) {
            s64 size = 0;
            if (R_SUCCEEDED(ncmContentStorageGetSizeFromContentId(&cs, &size, &id))) bytes += size;
        }
        std::string found = std::to_string(orphans.size()) + " unused files (" + formatSize(bytes) + "), "
                          + std::to_string(placeholders) + " unfinished";
        if (R_FAILED(rc)) status = where + ": could not check, nothing deleted.";
        else if (orphans.empty() && !placeholders) status = where + ": nothing to clean.";
        else if (!askYes(pad, "Clean " + where + "?", found)) status = where + ": " + found + ", kept.";
        else {
            int failed = 0;
            for (const auto& id : orphans) failed += R_FAILED(ncmContentStorageDelete(&cs, &id));
            ncmContentStorageCleanupAllPlaceHolder(&cs);
            status = where + ": removed " + found + (failed ? ", some failed." : ".");
        }
    }
    ncmContentStorageClose(&cs);
    ncmContentMetaDatabaseClose(&db);
    return status;
}

static std::vector<std::string> checkUpdates();  // online.hpp
static std::string syncClock();

static std::string resetAllVersions() {
    if (R_FAILED(avmInitialize())) return "Cannot open the version service.";
    NsApplicationRecord records[32];
    s32 n = 0, offset = 0, done = 0;
    while (R_SUCCEEDED(nsListApplicationRecord(records, 32, offset, &n)) && n > 0) {
        for (int i = 0; i < n; i++) done += R_SUCCEEDED(avmPushLaunchVersion(records[i].application_id, 0));
        offset += n;
    }
    avmExit();
    return "Reset for " + std::to_string(done) + " titles.";
}

// Returns false when the user asked to quit the app.
static bool runTools(PadState& pad) {
    int sel = 0;
    std::vector<std::string> results;
    const char* tools[] = {"Tickets", "Clean up unused content files", "Check for game updates", "Set the clock from the internet",
                           "Reset all required versions"};
    constexpr int TOOLS = 5;
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = padGetButtonsDown(&pad);
        if (k & HidNpadButton_Plus) return false;
        if (k & HidNpadButton_B) break;
        if (k & HidNpadButton_AnyDown) sel = (sel + 1) % TOOLS;
        if (k & HidNpadButton_AnyUp) sel = (sel + TOOLS - 1) % TOOLS;
        if (k & HidNpadButton_A) {
            results = {"Working..."};
            frame("Tools");
            at(15, 4); printf("Working...");
            consoleUpdate(NULL);
            results.clear();
            if (sel == 0) { if (!runTickets(pad)) return false; continue; }
            if (sel == 1) {
                ncmInitialize();
                results.push_back(cleanStorage(pad, NcmStorageId_SdCard, "SD card"));
                results.push_back(cleanStorage(pad, NcmStorageId_BuiltInUser, "System memory"));
                ncmExit();
            }
            if (sel == 2) results = checkUpdates();
            if (sel == 3) results = {syncClock()};
            if (sel == 4) results = {resetAllVersions()};
        }
        frame("Tools");
        for (int i = 0; i < TOOLS; i++) row(7 + i, tools[i], "", i == sel);
        for (size_t i = 0; i < results.size() && i < 26; i++) { at(14 + i, 4); printf("%.74s", results[i].c_str()); }
        at(42, 4); printf("A - open, B - back, (+) - exit");
        consoleUpdate(NULL);
    }
    return true;
}

// Every installed title by play time. Returns false when the user asked to quit the app.
static bool runActivity(PadState& pad) {
    frame("Activity log");
    at(7, 4); printf("Reading play statistics...");
    consoleUpdate(NULL);
    struct Line { std::string name; u64 time; u32 launches; };
    std::vector<Line> lines;
    NsApplicationRecord records[32];
    s32 n = 0, offset = 0;
    bool ok = R_SUCCEEDED(pdmqryInitialize());
    while (ok && R_SUCCEEDED(nsListApplicationRecord(records, 32, offset, &n)) && n > 0) {
        for (int i = 0; i < n; i++) {
            PdmPlayStatistics s = {};
            u64 id = records[i].application_id;
            if (R_SUCCEEDED(pdmqryQueryPlayStatisticsByApplicationId(id, false, &s)) && s.total_launches)
                lines.push_back({gameName(id), s.playtime, s.total_launches});
        }
        offset += n;
    }
    if (ok) pdmqryExit();
    std::sort(lines.begin(), lines.end(), [](const Line& a, const Line& b) { return a.time > b.time; });
    int sel = 0, count = lines.size();
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = padGetButtonsDown(&pad);
        if (k & HidNpadButton_Plus) return false;
        if (k & HidNpadButton_B) break;
        if (count && (k & HidNpadButton_AnyDown)) sel = (sel + 1) % count;
        if (count && (k & HidNpadButton_AnyUp)) sel = (sel + count - 1) % count;
        frame("Activity log");
        int top = sel / ROWS * ROWS;
        for (int i = top; i < count && i < top + ROWS; i++) {
            u64 minutes = lines[i].time / 60000000000ULL;
            row(7 + i - top, lines[i].name.substr(0, 44) + "  (" + std::to_string(lines[i].launches) + " launches)",
                std::to_string(minutes / 60) + "h " + std::to_string(minutes % 60) + "m", i == sel);
        }
        if (!count) { at(7, 4); printf("Nothing has been played yet."); }
        at(42, 4); printf("B - back, (+) - exit");
        consoleUpdate(NULL);
    }
    return true;
}
