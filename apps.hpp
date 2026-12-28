#pragma once
// Installed titles: list and details. Included by main.cpp after frame() and row().

struct Part { std::string label, where; u32 version; long long size; u64 id; u8 type; std::string content; };
struct Title {
    u64 id;
    std::string name, publisher, version, where, languages;
    long long size = 0;
    std::vector<Part> parts;
};

static NsApplicationControlData control;
constexpr int ICON = 256;
alignas(0x1000) static u8 iconPixels[ICON * ICON * 4];  // RGBA8

extern "C" ConsoleRenderer* getDefaultConsoleRenderer(void);

// Decodes the icon the console stores for this title. False means "show no icon".
static bool loadIcon(u64 id) {
    u64 got = 0;
    if (R_FAILED(nsGetApplicationControlData(NsApplicationControlSource_Storage, id, &control, sizeof control, &got))
        || got <= sizeof control.nacp) return false;
    CapsScreenShotDecodeOption opts = {};
    return R_SUCCEEDED(capsdcDecodeJpeg(ICON, ICON, &opts, control.icon, got - sizeof control.nacp,
                                        iconPixels, sizeof iconPixels));
}

// shortcut: mirrors libnx's private console_sw.c struct, recheck if a libnx update garbles the icon.
struct SwConsole { ConsoleRenderer base; Framebuffer fb; u16* pixels; u32 stride; bool ready; };

// Call after printing and before consoleUpdate().
static void drawIcon(int left, int top) {
    SwConsole* sw = (SwConsole*)getDefaultConsoleRenderer();
    if (!sw->pixels) return;
    for (int y = 0; y < ICON; y++)
        for (int x = 0; x < ICON; x++) {
            const u8* p = &iconPixels[(y * ICON + x) * 4];
            sw->pixels[(top + y) * sw->stride + left + x] = RGB565_FROM_RGB8(p[0], p[1], p[2]);
        }
}

// content gets the first half of the program (or data) content id.
static long long partSize(const NsApplicationContentMetaStatus& s, std::string& content) {
    NcmContentMetaDatabase db;
    if (R_FAILED(ncmOpenContentMetaDatabase(&db, (NcmStorageId)s.storageID))) return 0;
    NcmContentMetaKey key;
    long long total = 0;
    if (R_SUCCEEDED(ncmContentMetaDatabaseGetLatestContentMetaKey(&db, &key, s.application_id))) {
        NcmContentInfo info[16];
        s32 n = 0, start = 0;
        while (R_SUCCEEDED(ncmContentMetaDatabaseListContentInfo(&db, &n, info, 16, &key, start)) && n > 0) {
            for (int i = 0; i < n; i++) {
                u64 size = 0;
                ncmContentInfoSizeToU64(&info[i], &size);
                total += size;
                if (info[i].content_type == NcmContentType_Program || (content.empty() && info[i].content_type == NcmContentType_Data)) {
                    char hex[17];
                    for (int b = 0; b < 8; b++) snprintf(hex + b * 2, 3, "%02X", info[i].content_id.c[b]);
                    content = hex;
                }
            }
            start += n;
        }
    }
    ncmContentMetaDatabaseClose(&db);
    return total;
}

// The languages in the order of the NACP's flag bits, each listed once.
static std::string languageList(u32 flags) {
    static const char* const CODES[] = {"EN", "EN", "JA", "FR", "DE", "ES", "ES", "IT", "NL", "FR", "PT", "RU", "KO", "ZH", "ZH", "PT"};
    std::string out;
    for (int i = 0; i < 16; i++)
        if ((flags >> i & 1) && out.find(CODES[i]) == std::string::npos) out += (out.empty() ? "" : ",") + std::string(CODES[i]);
    return out;
}

static std::map<u64, std::string> titleNames;  // read from TITLES_FILE when first needed

// For a title whose own name cannot be read: titledb's, or else the id.
static std::string knownName(u64 id) {
    static bool read = false;
    if (!read) titleNames = readTitles(TITLES_FILE), read = true;
    auto known = titleNames.find(id);
    if (known != titleNames.end()) return known->second;
    char hex[17];
    snprintf(hex, sizeof hex, "%016lX", id);
    return hex;
}

static Title readTitle(u64 id) {
    Title t;
    t.id = id;

    u64 got = 0;
    NacpLanguageEntry* lang = nullptr;
    if (R_SUCCEEDED(nsGetApplicationControlData(NsApplicationControlSource_Storage, id, &control, sizeof control, &got))) {
        t.version.assign(control.nacp.display_version, strnlen(control.nacp.display_version, sizeof control.nacp.display_version));
        t.languages = languageList(control.nacp.supported_language_flag);
        // Handles the compressed title names of firmware 21+.
        if (R_SUCCEEDED(nsGetApplicationDesiredLanguage(&control.nacp, &lang)) && lang) {
            t.name = lang->name;
            t.publisher = lang->author;
        }
    }
    if (t.name.empty()) t.name = knownName(id);

    s32 count = 0, n = 0;
    if (R_FAILED(nsCountApplicationContentMeta(id, &count)) || count <= 0) return t;
    std::vector<NsApplicationContentMetaStatus> meta(count);
    if (R_FAILED(nsListApplicationContentMetaStatus(id, 0, meta.data(), count, &n))) return t;
    for (int i = 0; i < n; i++) {
        const auto& m = meta[i];
        std::string label = m.meta_type == NcmContentMetaType_Application ? "Base game"
                          : m.meta_type == NcmContentMetaType_Patch ? "Update"
                          : m.meta_type == NcmContentMetaType_AddOnContent ? "Add-on" : "Other";
        std::string where = m.storageID == NcmStorageId_SdCard ? "SD"
                          : m.storageID == NcmStorageId_BuiltInUser ? "NAND"
                          : m.storageID == NcmStorageId_GameCard ? "Card" : "?";
        std::string content;
        long long size = partSize(m, content);
        t.parts.push_back({label, where, m.version, size, m.application_id, m.meta_type, content});
        t.size += size;
        if (t.where.empty()) t.where = where;
        else if (t.where != where) t.where = "Mixed";
    }
    return t;
}

static std::string moveTitle(u64 app, NcmStorageId to);  // move.hpp
struct Part;
static std::string dumpPart(u64 app, const Part& part);  // dump.hpp
static std::string titleActions(PadState& pad, u64 app, const Part& selected);  // titles.hpp
static std::string playText(u64 app);
static std::string searchNames(const std::vector<std::string>& names, int& sel);  // viewer.hpp
static bool runVerify(PadState& pad, const std::vector<std::pair<u64, std::string>>& titles);  // verify.hpp

// Returns false when the user asked to quit the app.
static bool runApps(PadState& pad) {
    frame("Installed titles");
    at(7, 4); say("Reading your titles...");
    consoleUpdate(NULL);

    ncmInitialize();
    std::vector<Title> titles;
    NsApplicationRecord records[32];
    s32 n = 0, offset = 0;
    Result rc;
    while (R_SUCCEEDED(rc = nsListApplicationRecord(records, 32, offset, &n)) && n > 0) {
        for (int i = 0; i < n; i++) titles.push_back(readTitle(records[i].application_id));
        offset += n;
    }
    ncmExit();
    bool decoder = R_SUCCEEDED(capsdcInitialize()), hasIcon = false;

    bool moving = false, confirm = false, bySize = settings[LOOK_SORT].value, detail = false, quit = false, resort = true;
    int sel = 0, scroll = 0;  // scroll: highlighted part on the detail screen
    std::string played;
    std::string status;
    std::set<u64> marked;
    while (appletMainLoop()) {
        if (resort) {
            std::sort(titles.begin(), titles.end(), [bySize](const Title& a, const Title& b) {
                return bySize ? a.size > b.size : a.name < b.name;
            });
            resort = false;
        }
        padUpdate(&pad);
        u64 k = buttonsDown(pad);
        if (k & HidNpadButton_Plus) { quit = true; break; }
        int count = titles.size();
        int step = (k & HidNpadButton_AnyDown) ? 1 : (k & HidNpadButton_AnyUp) ? -1 : 0;
        if (!confirm && count && (k & HidNpadButton_Y)) {
            // The detail screen checks its own title, the list checks the marked ones.
            std::vector<std::pair<u64, std::string>> picked;
            for (int i = 0; i < count; i++)
                if (detail || marked.empty() ? i == sel : marked.count(titles[i].id) > 0)
                    picked.push_back({titles[i].id, titles[i].name});
            if (!runVerify(pad, picked)) { quit = true; break; }
            continue;
        }
        if (confirm) {
            if (k & HidNpadButton_Y) {
                // The detail screen acts on its own title, the list on the marked ones.
                std::vector<u64> ids(marked.begin(), marked.end());
                if (detail || ids.empty()) ids = {titles[sel].id};
                bool allSd = true;
                for (const Title& t : titles)
                    if (std::count(ids.begin(), ids.end(), t.id)) allSd = allSd && t.where == "SD";
                appletLockExit();
                appletSetMediaPlaybackState(true);
                size_t ok = 0;
                std::string error;
                for (u64 id : ids) {
                    auto it = std::find_if(titles.begin(), titles.end(), [id](const Title& t) { return t.id == id; });
                    if (it == titles.end()) continue;
                    if (moving) {
                        std::string result = moveTitle(id, allSd ? NcmStorageId_BuiltInUser : NcmStorageId_SdCard);
                        ncmInitialize();
                        *it = readTitle(id);
                        ncmExit();
                        if (result != "Moved." && result != "It is already there.") { error = result; break; }
                    } else {
                        Result del = nsDeleteApplicationCompletely(id);
                        if (R_FAILED(del)) { error = "Delete failed. Close the game first."; break; }
                        titles.erase(it);
                        detail = false;
                    }
                    ok++;
                    marked.erase(id);
                }
                appletSetMediaPlaybackState(false);
                appletUnlockExit();
                status = std::to_string(ok) + " of " + std::to_string(ids.size()) + (moving ? " moved. " : " deleted. ") + error;
                sel = std::max(0, std::min(sel, (int)titles.size() - 1));
                count = titles.size();
                hasIcon = detail && decoder && loadIcon(titles[sel].id);
                confirm = false;
            } else if (k & HidNpadButton_B) confirm = false;
        } else if (detail) {
            scroll = std::max(0, std::min(scroll + step, (int)titles[sel].parts.size() - 1));
            if ((k & HidNpadButton_A) && !titles[sel].parts.empty()) {
                u64 id = titles[sel].id;
                status = titleActions(pad, id, titles[sel].parts[scroll]);
                ncmInitialize();
                titles[sel] = readTitle(id);
                ncmExit();
                scroll = 0;
                hasIcon = decoder && loadIcon(id);
                continue;
            }
            if (k & HidNpadButton_B) detail = false;
            if (k & (HidNpadButton_X | HidNpadButton_L)) { confirm = true; moving = k & HidNpadButton_L; }
        } else {
            if (k & HidNpadButton_B) break;
            if (count && step) { sel = (sel + step + count) % count; status.clear(); }
            if (count && (k & (HidNpadButton_X | HidNpadButton_L))) { confirm = true; moving = k & HidNpadButton_L; }
            if (count && (k & HidNpadButton_A)) { detail = true; scroll = 0; status.clear(); played = playText(titles[sel].id); hasIcon = decoder && loadIcon(titles[sel].id); }
            if (count && (k & HidNpadButton_ZR)) {
                if (!marked.erase(titles[sel].id)) marked.insert(titles[sel].id);
                sel = (sel + 1) % count;
            }
            if (k & HidNpadButton_ZL) {
                if ((int)marked.size() == count) marked.clear();
                else for (const Title& t : titles) marked.insert(t.id);
            }
            if (count && (k & HidNpadButton_Minus)) {
                std::vector<std::string> names;
                for (const Title& t : titles) names.push_back(t.name);
                status = searchNames(names, sel);
            }
            if (k & HidNpadButton_R) { bySize = !bySize; resort = true; sel = 0; continue; }
        }

        if (detail) {
            const Title& t = titles[sel];
            frame(t.name);
            char id[17];
            snprintf(id, sizeof id, "%016lX", t.id);
            const std::pair<const char*, std::string> fields[] = {
                {"TitleId", id}, {"Name", t.name}, {"Author", t.publisher}, {"Version", t.version},
                {"Language", t.languages}, {"Played", tr(played)}, {"Total size", formatSize(t.size)}, {"Stored on", tr(t.where)}};
            int line = 7;
            for (const auto& f : fields) { at(line++, 37); printf("%s : %.31s", glyphs(column(tr(f.first), 10)).c_str(), glyphs(f.second).c_str()); }
            std::string rule(78, '\xc4');
            at(24, 2); printf("%s", rule.c_str());
            at(24, 6); say(" " + tr("Content records") + " ");
            int top = scroll / 13 * 13;
            for (int i = top; i < (int)t.parts.size() && i < top + 13; i++) {
                const Part& p = t.parts[i];
                std::string left = "[ " + column(tr(p.where), 5) + "] " + column(tr(p.label == "Base game" ? "Application" : p.label), 11)
                                 + " \xb3 " + column(p.content, 16) + " \xb3 " + tr("Version") + " " + std::to_string(p.version >> 16)
                                 + " [v" + std::to_string(p.version) + "]";
                row(26 + i - top, left, formatSize(p.size), i == scroll);
            }
            at(42, 4); say("A - actions, Y - check, L - move, X - delete, B - back");
            at(40, 4); say(status);
            if (hasIcon && !confirm) drawIcon(24, 96);
        } else {
            frame("Installed titles: " + std::to_string(count) + (bySize ? ", largest first" : ", A to Z"));
            int top = sel / ROWS * ROWS;
            for (int i = top; i < count && i < top + ROWS; i++) {
                const Title& t = titles[i];
                std::string left = (marked.count(t.id) ? "* " : "  ") + column(tr(t.where), 5) + " " + t.name;
                row(7 + i - top, left, formatSize(t.size), i == sel);
            }
            at(40, 4); say(status);
            if (R_FAILED(rc)) { at(41, 4); say(failed("Could not read the title list", rc)); }
            at(42, 4); say("A info Y check L move X delete R sort ZR mark ZL all (-) search B back");
        }
        if (confirm) {
            const Title& t = titles[sel];
            std::string lines[] = {"", "Delete this game, its updates", "and its add-ons?", "",
                                         t.name, formatSize(t.size), "", "Save data is kept.", "",
                                         "Y - delete    B - cancel", ""};
            if (moving) {
                NcmStorageId to = t.where == "SD" ? NcmStorageId_BuiltInUser : NcmStorageId_SdCard;
                s64 free = 0;
                nsGetFreeSpaceSize(to, &free);
                lines[1] = std::string("Move to ") + (to == NcmStorageId_SdCard ? "SD card?" : "system memory?");
                lines[2] = "Close the game first.";
                lines[7] = "Free there: " + formatSize(free);
                lines[9] = "Y - move    B - cancel";
            }
            if (!detail && !marked.empty()) {
                long long size = 0;
                bool allSd = true;
                for (const Title& m : titles)
                    if (marked.count(m.id)) { size += m.size; allSd = allSd && m.where == "SD"; }
                std::string n = std::to_string(marked.size()) + " marked titles";
                lines[1] = moving ? "Move " + n : "Delete " + n + ",";
                lines[2] = moving ? (allSd ? "to system memory?" : "to the SD card?") : "with updates and add-ons?";
                lines[4] = formatSize(size);
                lines[5] = moving ? "Close the games first." : "";
                if (moving) {
                    s64 free = 0;
                    nsGetFreeSpaceSize(allSd ? NcmStorageId_BuiltInUser : NcmStorageId_SdCard, &free);
                    lines[7] = "Free there: " + formatSize(free);
                }
            }
            std::vector<std::string> shown;  // the line around the box takes the place of the first and last
            for (int i = 1; i < 10; i++) shown.push_back(lines[i] == t.name ? lines[i] : tr(lines[i]));
            box(16, 20, 40, shown);
        }
        consoleUpdate(NULL);
    }
    if (decoder) capsdcExit();
    return !quit;
}
