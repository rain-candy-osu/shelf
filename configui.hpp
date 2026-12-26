#pragma once
// Settings screen. Included by main.cpp after fileops.hpp (for askName).

static void applyColor() {
    const char* codes[] = {"45", "48;2;0;0;200", "40", "42", "41"};  // ANSI backgrounds, in the order of the choices
    snprintf(normalColor, sizeof normalColor, "\x1b[0m\x1b[%sm\x1b[37;1m", codes[settings[LOOK_COLOR].value]);
}

// Returns false when the user asked to quit the app.
static bool runConfig(PadState& pad) {
    int sel = 0;
    bool quit = false;
    std::string status;
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = padGetButtonsDown(&pad);
        if (k & HidNpadButton_Plus) { quit = true; break; }
        if (k & HidNpadButton_B) break;
        if (k & HidNpadButton_AnyDown) sel = (sel + 1) % SETTINGS;
        if (k & HidNpadButton_AnyUp) sel = (sel + SETTINGS - 1) % SETTINGS;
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
            applyColor();
        }

        frame("Settings");
        int line = 7, top = sel < 20 ? 0 : SETTINGS - 20;
        for (int i = top; i < SETTINGS && i < top + 24 && line < 40; i++) {
            const Setting& s = settings[i];
            if (s.section) { if (i != top) line++; at(line++, 3); printf("-- %s --", s.section); }
            row(line++, std::string("  ") + s.label, s.choices[s.value], i == sel);
        }
        at(41, 4); printf("%s", status.c_str());
        at(42, 4); printf("A / left / right - change, B - save and back");
        consoleUpdate(NULL);
    }
    mkdir("sdmc:/shelf", 0777);
    saveConfig("sdmc:/shelf/config.ini");
    return !quit;
}
