#pragma once
// Settings stored as key=number lines. Unknown keys and bad values keep the defaults.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

enum { MENU_FILES, MENU_APPS, MENU_SAVES, MENU_USB, MENU_FTP, MENU_HTTP,
       USB_SD, USB_SAVES, USB_ALBUM, USB_INBOX, USB_CLEAN, USB_SCREEN, USB_GAMES, USB_MODS, USB_NAND,
       FTP_PORT, FTP_FIXED, LOOK_COLOR, LOOK_SORT, INSTALL_TO, INSTALL_CLEAN, UPDATE_CHECK,
       LANGUAGE, SETTINGS };  // the language has its own main menu entry, after what the settings screen lists

struct Setting { const char *section, *key, *label; std::vector<const char*> choices; int value; };

static Setting settings[SETTINGS] = {
    {"Main menu", "menu_files", "File browser", {"Hidden", "Shown"}, 1},
    {nullptr, "menu_apps", "Installed applications", {"Hidden", "Shown"}, 1},
    {nullptr, "menu_saves", "Save manager", {"Hidden", "Shown"}, 1},
    {nullptr, "menu_usb", "USB transfer", {"Hidden", "Shown"}, 1},
    {nullptr, "menu_ftp", "FTP server", {"Hidden", "Shown"}, 1},
    {nullptr, "menu_http", "HTTP server", {"Hidden", "Shown"}, 1},
    {"USB transfer", "usb_sd", "SD card drive", {"Off", "On"}, 1},
    {nullptr, "usb_saves", "Saves drive (read-only)", {"Off", "On"}, 1},
    {nullptr, "usb_album", "Album drives (read-only)", {"Off", "On"}, 0},
    {nullptr, "usb_inbox", "Installing over USB", {"Off", "On"}, 1},
    {nullptr, "usb_clean", "Delete package after install", {"Keep", "Delete"}, 1},
    {nullptr, "usb_screen", "Screen off during transfer", {"No", "Yes"}, 0},
    {nullptr, "usb_games", "Installed games drive", {"Off", "On"}, 1},
    {nullptr, "usb_mods", "Mods & cheats drive", {"Off", "On"}, 1},
    {nullptr, "usb_nand", "NAND drives (read-only)", {"Off", "On"}, 0},
    {"FTP", "ftp_port", "Port", {"5000", "2121", "21"}, 0},
    {nullptr, "ftp_fixed", "Password", {"New each time", "Fixed"}, 0},
    {"Look", "color", "Background", {"Purple", "Blue", "Black", "Green", "Red"}, 1},
    {nullptr, "sort", "Sort applications by", {"Name", "Size"}, 0},
    {"Install", "install_to", "Default destination", {"SD card", "System memory", "Most free space"}, 0},
    {nullptr, "install_clean", "Package on SD after install", {"Keep", "Delete"}, 0},
    {"Updates", "update_check", "Check when Shelf starts", {"Off", "On"}, 1},
    {nullptr, "language", "Language", {"English", "Italiano", "Deutsch", "Français", "Español", "Português", "Русский"}, 0},
};
static std::string ftpPassword;  // used when the password is "Fixed"
static std::string skipVersion;  // the release the user does not want to hear about

inline void loadConfig(const std::string& path) {
    FILE* f = fopen(path.c_str(), "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq++ = 0;
        if (!strcmp(line, "ftp_password")) ftpPassword = eq;
        if (!strcmp(line, "skip_version")) skipVersion = eq;
        for (Setting& s : settings) {
            char* end;
            long v = strtol(eq, &end, 10);
            if (!strcmp(line, s.key) && end != eq && !*end && v >= 0 && v < (long)s.choices.size()) s.value = v;
        }
    }
    fclose(f);
}

inline bool saveConfig(const std::string& path) {
    FILE* f = fopen(path.c_str(), "w");
    if (!f) return false;
    for (const Setting& s : settings) fprintf(f, "%s=%d\n", s.key, s.value);
    fprintf(f, "ftp_password=%s\n", ftpPassword.c_str());
    fprintf(f, "skip_version=%s\n", skipVersion.c_str());
    return fclose(f) == 0;
}
