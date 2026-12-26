#pragma once
// Reads every installed file of a title and checks it against its content id. Read-only.
// Included by main.cpp after move.hpp (for streamContent and readRecord).

struct Check { NcmStorageId storage; NcmContentId id; u64 size; size_t line; };

// Appends one report line per installed part, and the files each one needs checked.
static void planCheck(u64 app, std::vector<std::string>& report, std::vector<Check>& checks) {
    std::vector<Meta> metas;
    if (!readRecord(app, metas)) { report.push_back("  Cannot read what is installed."); return; }
    for (const Meta& m : metas) {
        std::string name = std::string(m.type == 0x80 ? "  Base game" : m.type == 0x81 ? "  Update" : "  Add-on")
                         + " v" + std::to_string(m.version);
        NcmContentMetaDatabase db;
        NcmContentMetaKey key;
        NcmContentInfo batch[16];
        s32 n = 0, start = 0;
        Result rc = ncmOpenContentMetaDatabase(&db, (NcmStorageId)m.storage);
        if (R_SUCCEEDED(rc)) {
            rc = ncmContentMetaDatabaseGetLatestContentMetaKey(&db, &key, m.id);
            while (R_SUCCEEDED(rc) && R_SUCCEEDED(rc = ncmContentMetaDatabaseListContentInfo(&db, &n, batch, 16, &key, start)) && n > 0) {
                for (int i = 0; i < n; i++) {
                    if (batch[i].content_type == NcmContentType_DeltaFragment) continue;  // often not installed
                    u64 size = 0;
                    ncmContentInfoSizeToU64(&batch[i], &size);
                    checks.push_back({(NcmStorageId)m.storage, batch[i].content_id, size, report.size()});
                }
                start += n;
            }
            ncmContentMetaDatabaseClose(&db);
        }
        report.push_back(name + (R_FAILED(rc) ? ": cannot read its database entry" : ": OK"));
    }
}

// Returns false when the user asked to quit the app.
static bool runVerify(PadState& pad, const std::vector<std::pair<u64, std::string>>& titles) {
    std::vector<std::string> report;
    std::vector<Check> checks;
    ncmInitialize();
    for (const auto& [id, name] : titles) {
        report.push_back(name);
        planCheck(id, report, checks);
    }
    u64 total = 0;
    for (const Check& c : checks) total += c.size;

    appletLockExit();
    appletSetMediaPlaybackState(true);
    jobStart("Checking installed files", total);
    size_t checked = 0;
    for (const Check& c : checks) {
        NcmContentStorage cs;
        u8 hash[32];
        std::string error = "cannot open the storage";
        if (R_SUCCEEDED(ncmOpenContentStorage(&cs, c.storage))) {
            error = streamContent(cs, c.id, c.size, hash);
            s64 actual = 0;
            if (error.empty() && (R_FAILED(ncmContentStorageGetSizeFromContentId(&cs, &actual, &c.id)) || (u64)actual != c.size))
                error = "a file has the wrong size";
            if (error.empty() && memcmp(hash, c.id.c, 16)) error = "a file does not match its hash";
            ncmContentStorageClose(&cs);
        }
        if (job.cancelled) break;
        if (!error.empty()) {
            std::string& line = report[c.line];
            line = line.substr(0, line.find(':')) + ": FAILED, " + error;
        }
        checked++;
    }
    appletSetMediaPlaybackState(false);
    appletUnlockExit();
    ncmExit();
    if (checked < checks.size())  // unfinished parts must not read as passed
        for (size_t i = checks[checked].line; i < report.size(); i++) {
            size_t ok = report[i].rfind(": OK");
            if (ok != std::string::npos) report[i].replace(ok, 4, ": not checked");
        }

    int top = 0, count = report.size();
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = padGetButtonsDown(&pad);
        if (k & HidNpadButton_Plus) return false;
        if (k & HidNpadButton_B) break;
        if (k & HidNpadButton_AnyDown) top = std::max(0, std::min(top + 1, count - ROWS));
        if (k & HidNpadButton_AnyUp) top = std::max(0, top - 1);
        frame(checked < checks.size() ? "Check cancelled" : "Check finished");
        for (int i = top; i < count && i < top + ROWS; i++) { at(7 + i - top, 4); printf("%.74s", report[i].c_str()); }
        at(42, 4); printf("B - back, up / down - scroll, (+) - exit");
        consoleUpdate(NULL);
    }
    return true;
}
