#pragma once
// The Tools screen and what it offers beyond titles.hpp and online.hpp. Included by main.cpp after online.hpp.

using Lines = std::vector<std::string>;

static std::string failed(const char* what, Result rc) {
    char text[96];
    snprintf(text, sizeof text, "%s (0x%x).", what, rc);
    return text;
}

// Every title with an icon on the home menu, in the console's own order.
static std::vector<u64> titleIds() {
    std::vector<u64> out;
    NsApplicationRecord records[32];
    s32 n = 0;
    while (R_SUCCEEDED(nsListApplicationRecord(records, 32, out.size(), &n)) && n > 0)
        for (int i = 0; i < n; i++) out.push_back(records[i].application_id);
    return out;
}

// False for an entry with no files behind it: a fake one, an archived game or a game card that is not inserted.
static bool hasFiles(u64 app) {
    bool any = false;
    return R_FAILED(nsIsAnyApplicationEntityInstalled(app, &any)) || any;
}

static std::string randomGame() {
    u64 self = 0;  // Shelf runs in place of a game
    svcGetInfo(&self, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
    std::vector<u64> games;
    for (u64 id : titleIds()) if (id != self && hasFiles(id)) games.push_back(id);
    if (games.empty()) return "No games are installed.";
    u64 pick = games[randomGet64() % games.size()];
    return asciiName(gameName(pick)).substr(0, 20) + ": " + launchTitle(pick);
}

static Lines systemInfo() {
    Lines out;
    auto add = [&](const char* label, const std::string& value) {
        char line[96];
        snprintf(line, sizeof line, "%-16s %.70s", label, value.c_str());
        out.push_back(line);
    };
    u32 v = hosversionGet();
    add("Firmware", std::to_string(HOSVER_MAJOR(v)) + "." + std::to_string(HOSVER_MINOR(v)) + "." + std::to_string(HOSVER_MICRO(v)));
    if (R_SUCCEEDED(splInitialize())) {
        u64 ams = 0;
        if (R_SUCCEEDED(splGetConfig((SplConfigItem)65000, &ams)))  // Atmosphere's own item
            add("Atmosphere", std::to_string(ams >> 56) + "." + std::to_string(ams >> 48 & 255) + "." + std::to_string(ams >> 40 & 255));
        splExit();
    }
    add("System memory is", emummc ? "emuMMC" : "sysMMC");
    if (R_SUCCEEDED(setsysInitialize())) {
        SetSysProductModel model = SetSysProductModel_Invalid;
        SetSysSerialNumber serial = {};
        SetSysDeviceNickName nick = {};
        const char* models[] = {"Unknown", "Switch (Erista)", "Switch (Copper)", "Switch (Mariko)", "Switch Lite", "Calcio", "Switch OLED"};
        if (R_SUCCEEDED(setsysGetProductModel(&model))) add("Model", models[(unsigned)model < 7 ? model : 0]);
        if (R_SUCCEEDED(setsysGetDeviceNickname(&nick))) add("Name", nick.nickname);
        if (R_SUCCEEDED(setsysGetSerialNumber(&serial))) add("Serial number", serial.number);
        setsysExit();
    }
    add("SD card free", space(NcmStorageId_SdCard));
    add("System free", space(NcmStorageId_BuiltInUser));
    u32 charge = 0, ip = 0;
    double health = 0;
    if (R_SUCCEEDED(psmGetBatteryChargePercentage(&charge))) add("Battery", std::to_string(charge) + "%");
    if (R_SUCCEEDED(psmGetBatteryAgePercentage(&health))) add("Battery health", std::to_string((int)health) + "%");
    float degrees = 0;
    if (hasTemperature && R_SUCCEEDED(tsSessionGetTemperature(&temperature, &degrees))) add("Temperature", std::to_string((int)degrees) + " C");
    if (R_SUCCEEDED(nifmInitialize(NifmServiceType_User))) {
        char text[16];
        nifmGetCurrentIpAddress(&ip);
        snprintf(text, sizeof text, "%u.%u.%u.%u", ip & 255, ip >> 8 & 255, ip >> 16 & 255, ip >> 24);
        add("IP address", ip ? text : "not connected");
        nifmExit();
    }
    add("Installed titles", std::to_string(titleIds().size()));
    return out;
}

static std::string deleteParental(PadState& pad) {
    Result rc = pctlInitialize();
    if (R_FAILED(rc)) return failed("Cannot open parental controls", rc);
    bool on = false, paired = false;
    pctlIsRestrictionEnabled(&on);
    pctlIsPairingActive(&paired);
    std::string status = "Parental controls are not set up.";
    if (on || paired) {
        status = "";
        if (askYes(pad, "Delete the parental controls?", "The PIN, limits and phone app link all go.")) {
            Service* srv = pctlGetServiceSession_Service();
            if (paired) rc = serviceDispatch(srv, 1941);              // DeletePairing
            if (R_SUCCEEDED(rc)) rc = serviceDispatch(srv, 1043);     // DeleteSettings
            status = R_FAILED(rc) ? failed("Could not delete them", rc) : "Parental controls deleted.";
        }
    }
    pctlExit();
    return status;
}

static std::string deleteUser(PadState& pad) {
    Result rc = accountInitialize(AccountServiceType_Administrator);
    if (R_FAILED(rc)) return failed("Cannot open the user list", rc);
    AccountUid users[ACC_USER_LIST_SIZE];
    s32 n = 0;
    std::string status;
    rc = accountListAllUsers(users, ACC_USER_LIST_SIZE, &n);
    if (R_FAILED(rc)) status = failed("Cannot read the user list", rc);
    else if (n < 2) status = "This is the only user, and the console needs one.";
    else {
        Lines names;
        for (int i = 0; i < n; i++) names.push_back(userName(users[i]));
        int pick = popupMenu(pad, names);
        if (pick >= 0 && askYes(pad, "Delete the user " + names[pick] + "?", "Cannot be undone. Their saves stay under Saves.")) {
            rc = serviceDispatchIn(accountGetServiceSession(), 203, users[pick]);  // DeleteUser
            status = R_FAILED(rc) ? failed("Could not delete the user", rc) : "Deleted " + names[pick] + ".";
        }
    }
    accountExit();
    return status;
}

struct WifiProfile { Uuid id; char name[0x40]; u8 type, interface, ssidLength; char ssid[0x20]; u8 authentication, encryption; };
static_assert(sizeof(WifiProfile) == 0x75);

static std::string deleteWifi(PadState& pad) {
    Result rc = nifmInitialize(NifmServiceType_Admin);
    if (R_FAILED(rc)) return failed("Cannot open the network settings", rc);
    std::vector<WifiProfile> profiles(32);  // the console keeps up to 32
    Service* srv = nifmGetServiceSession_GeneralService();
    s32 n = 0;
    std::string status;
    const u8 made = 1;  // by the user
    rc = serviceDispatchInOut(srv, 7, made, n,  // EnumerateNetworkProfiles
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
        .buffers = { { profiles.data(), profiles.size() * sizeof(WifiProfile) } });
    profiles.resize(std::max(0, std::min<s32>(n, profiles.size())));
    if (R_FAILED(rc)) status = failed("Cannot read the networks", rc);
    // The console's own Ethernet profile is in the list too, and has to stay.
    profiles.erase(std::remove_if(profiles.begin(), profiles.end(), [](const WifiProfile& p) { return p.interface != 1; }), profiles.end());
    if (R_SUCCEEDED(rc) && profiles.empty()) status = "No Wi-Fi networks are saved.";
    if (!profiles.empty()) {
        Lines names;
        for (const auto& p : profiles) names.push_back(printable(std::string(p.ssid, std::min<size_t>(p.ssidLength, sizeof p.ssid))));
        int pick = popupMenu(pad, names);
        if (pick >= 0 && askYes(pad, "Forget " + names[pick] + "?", "You need its password to connect again.")) {
            rc = serviceDispatchIn(srv, 10, profiles[pick].id);  // RemoveNetworkProfile
            status = R_FAILED(rc) ? failed("Could not delete it", rc) : "Deleted " + names[pick] + ".";
        }
    }
    nifmExit();
    return status;
}

// A home menu entry for a base game that has no files.
static std::string createFake() {
    std::string text;
    if (!typeText("Title ID of the base game", "0100", text)) return "";
    char* end;
    u64 id = strtoull(text.c_str(), &end, 16);
    if (text.size() != 16 || *end || id >> 56 != 1 || id & 0x1FFF) return "A base game's ID has 16 digits, starts with 01 and ends in 000.";
    std::vector<u64> ids = titleIds();
    if (std::count(ids.begin(), ids.end(), id)) return "That title is already on the console.";
    return writeRecord(id, {{id, 0, NcmContentMetaType_Application, NcmStorageId_SdCard}}, false)
        ? "Created. To remove it, delete it under Installed games." : "Could not create it.";
}

// The console sorts by last use, so using the real titles, oldest first, leaves the empty ones at the end.
static std::string fakesLast() {
    std::vector<u64> ids = titleIds(), real;
    for (u64 id : ids) if (hasFiles(id)) real.push_back(id);
    if (real.size() == ids.size()) return "Every entry has its game, nothing to move.";
    int bad = 0;
    for (size_t i = real.size(); i-- > 0;) bad += R_FAILED(nsTouchApplication(real[i]));
    return bad ? "Could not move past " + std::to_string(bad) + " titles." : "Moved " + std::to_string(ids.size() - real.size()) + " to the end.";
}

static size_t scanTitles(char* data, size_t, size_t n, void* scanner) {
    ((TitleScanner*)scanner)->feed(data, n);
    return jobTick(n) ? n : 0;
}

static std::string updateTitleDb() {
    Network net;
    CURL* c = net.ok ? curl_easy_init() : nullptr;
    if (!c) return "No network.";
    std::map<u64, std::string> names;
    TitleScanner scanner;
    scanner.found = [&](u64 id, const std::string& name) { names.emplace(id, name); };  // a Switch 2 edition repeats the id later
    std::string unused;
    request(c, "https://raw.githubusercontent.com/blawar/titledb/master/US.en.json", unused);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, scanTitles);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &scanner);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "gzip");  // 100 MB otherwise
    jobStart("Downloading title names", 0);
    CURLcode rc = curl_easy_perform(c);
    curl_easy_cleanup(c);
    if (job.cancelled) return "Cancelled.";
    if (rc) return std::string("Download failed: ") + curl_easy_strerror(rc) + ".";
    if (names.empty()) return "The list has a format Shelf does not know.";

    mkdir("sdmc:/shelf", 0777);
    std::string partial = std::string(TITLES_FILE) + ".partial";
    FILE* f = fopen(partial.c_str(), "w");
    for (const auto& [id, name] : names) if (f) fprintf(f, "%016lX|%s\n", id, name.c_str());
    bool ok = f && !ferror(f);
    if (f && fclose(f)) ok = false;
    if (ok) remove(TITLES_FILE), ok = !rename(partial.c_str(), TITLES_FILE);
    if (!ok) return "Could not write to the SD card.";
    titleNames = names;
    return std::to_string(names.size()) + " title names saved.";
}

// Zeros over deleted data make an image of the card compress well.
static std::string zeroFill(PadState& pad) {
    const std::string dir = "sdmc:/shelf/zeros/";
    s64 free = 0;
    if (R_FAILED(nsGetFreeSpaceSize(NcmStorageId_SdCard, &free))) return "Cannot read the free space.";
    if (!askYes(pad, "Write zeros to all free space on the SD card?", formatSize(free) + ". Slow, and it wears the card a little.")) return "";
    mkdir("sdmc:/shelf", 0777);
    mkdir(dir.c_str(), 0777);
    removeContents(dir);  // left over if the console was turned off half way
    appletLockExit();
    appletSetMediaPlaybackState(true);
    jobStart("Filling free space with zeros", free);
    static u8 zeros[0x400000];  // not const, which would put it in the NRO
    bool full = false;
    for (int i = 0; !full && !job.cancelled; i++) {  // files of 2 GB, FAT32 takes no more than 4
        FILE* f = fopen((dir + std::to_string(i)).c_str(), "wb");
        if (!f) break;
        setvbuf(f, NULL, _IONBF, 0);
        for (int part = 0; part < 512 && !full && !job.cancelled; part++) {
            full = fwrite(zeros, 1, sizeof zeros, f) != sizeof zeros;
            if (!full) jobTick(sizeof zeros);
        }
        fclose(f);
    }
    s64 left = 0;  // a write that failed with room to spare is a card problem, not a full card
    full = full && R_SUCCEEDED(nsGetFreeSpaceSize(NcmStorageId_SdCard, &left)) && left < 2 * (s64)sizeof zeros;
    bool cleaned = removeContents(dir) && !rmdir(dir.c_str());
    appletSetMediaPlaybackState(false);
    appletUnlockExit();
    if (!cleaned) return "Could not delete the zeros. Delete /shelf/zeros yourself.";
    return job.cancelled ? "Cancelled." : full ? "Done, all but the last few MB are zeros." : "Stopped early: writing to the SD card failed.";
}

// Returns false when the user asked to quit the app.
static bool runTools(PadState& pad) {
    static const struct { const char* label; Lines (*run)(PadState&); } tools[] = {
        {"Tickets", nullptr},
        {"Clean up unused content files", [](PadState& pad) {
            ncmInitialize();
            Lines out = {cleanStorage(pad, NcmStorageId_SdCard, "SD card"), cleanStorage(pad, NcmStorageId_BuiltInUser, "System memory")};
            ncmExit();
            return out;
        }},
        {"Delete parental controls", [](PadState& pad) { return Lines{deleteParental(pad)}; }},
        {"Delete a user", [](PadState& pad) { return Lines{deleteUser(pad)}; }},
        {"Delete a Wi-Fi network", [](PadState& pad) { return Lines{deleteWifi(pad)}; }},
        {"Start a random game", [](PadState&) { return Lines{randomGame()}; }},
        {"System information", [](PadState&) { return systemInfo(); }},
        {"Create an empty title entry", [](PadState&) { return Lines{createFake()}; }},
        {"Move empty title entries to the end", [](PadState&) { return Lines{fakesLast()}; }},
        {"Set the clock from the internet", [](PadState&) { return Lines{syncClock()}; }},
        {"Check for game updates", [](PadState&) { return checkUpdates(); }},
        {"Download title names (TitleDB)", [](PadState&) { return Lines{updateTitleDb()}; }},
        {"Reset all required versions", [](PadState&) { return Lines{resetAllVersions()}; }},
        {"Fill free SD card space with zeros", [](PadState& pad) { return Lines{zeroFill(pad)}; }},
    };
    constexpr int TOOLS = sizeof tools / sizeof *tools, FIRST = 9 + TOOLS;
    int sel = 0;
    Lines results;
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = padGetButtonsDown(&pad);
        if (k & HidNpadButton_Plus) return false;
        if (k & HidNpadButton_B) break;
        if (k & HidNpadButton_AnyDown) sel = (sel + 1) % TOOLS;
        if (k & HidNpadButton_AnyUp) sel = (sel + TOOLS - 1) % TOOLS;
        if (k & HidNpadButton_A) {
            results.clear();
            frame("Tools");
            at(FIRST, 4); printf("Working...");
            consoleUpdate(NULL);
            if (!tools[sel].run) { if (!runTickets(pad)) return false; continue; }
            results = tools[sel].run(pad);
        }
        frame("Tools");
        for (int i = 0; i < TOOLS; i++) row(7 + i, tools[i].label, "", i == sel);
        for (int i = 0; i < (int)results.size() && FIRST + i < 42; i++) {
            at(FIRST + i, 4);
            // shortcut: 19 lines fit, make the list scroll if someone has more updates than that.
            if (FIRST + i == 41 && (int)results.size() > i + 1) printf("... and %d more", (int)results.size() - i);
            else printf("%.74s", results[i].c_str());
        }
        at(42, 4); printf("A - open, B - back, (+) - exit");
        consoleUpdate(NULL);
    }
    return true;
}
