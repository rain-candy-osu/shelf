#pragma once
// Settings screen. Included by main.cpp after fileops.hpp (for askName).

static void applyColor() {
    const char* codes[] = {"45", "48;2;0;0;128", "40", "42", "41"};  // ANSI backgrounds, in the order of the choices
    snprintf(normalColor, sizeof normalColor, "\x1b[0m\x1b[%sm\x1b[37;1m", codes[settings[LOOK_COLOR].value]);
}

// Returns false when the user asked to quit the app.
static bool runConfig(PadState& pad) {
    int sel = 0;
    bool quit = false;
    std::string status;
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = buttonsDown(pad);
        if (k & HidNpadButton_Plus) { quit = true; break; }
        if (k & HidNpadButton_B) break;
        if (k & HidNpadButton_AnyDown) sel = (sel + 1) % LANGUAGE;
        if (k & HidNpadButton_AnyUp) sel = (sel + LANGUAGE - 1) % LANGUAGE;
        int step = (k & (HidNpadButton_A | HidNpadButton_AnyRight)) ? 1 : (k & HidNpadButton_AnyLeft) ? -1 : 0;
        if (step) {
            Setting& s = settings[sel];
            int n = s.choices.size();
            s.value = (s.value + step + n) % n;
            status.clear();
            if (sel == FTP_FIXED && s.value) {
                std::string text;
                if (askName("FTP password (6 or more characters)", ftpPassword, text) && text.size() >= 6) ftpPassword = text;
                else if (ftpPassword.size() < 6) { s.value = 0; status = "Password not set: it needs 6 characters."; }
            }
            if (sel == UPDATE_CHECK && !s.value)
                s.value = !askYes(pad, "Turn off the update check?", "You will have to get new features and bug fixes", "by hand, and some of those fixes may be critical.");
            applyColor();
        }

        frame("Settings");
        int line = 7;  // the last one ends up on row 39, and 40 is the end
        for (int i = 0; i < LANGUAGE; i++) {
            const Setting& s = settings[i];
            if (s.section) { if (i) line++; at(line++, 3); say("-- " + tr(s.section) + " --"); }
            row(line++, "  " + tr(s.label), tr(s.choices[s.value]), i == sel);
        }
        at(41, 4); say(status);
        at(42, 4); say("A / left / right - change, B - save and back");
        consoleUpdate(NULL);
    }
    mkdir("sdmc:/shelf", 0777);
    saveConfig("sdmc:/shelf/config.ini");
    return !quit;
}

static void pickLanguage(PadState& pad) {
    Setting& language = settings[LANGUAGE];
    int pick = popupMenu(pad, std::vector<std::string>(language.choices.begin(), language.choices.end()));
    if (pick < 0) return;
    language.value = pick;
    mkdir("sdmc:/shelf", 0777);
    saveConfig("sdmc:/shelf/config.ini");
}
