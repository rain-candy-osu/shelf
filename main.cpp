#include <switch.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <set>
#include <vector>
#include "paths.hpp"
#include "config.hpp"
#include "lang.hpp"
#include "titledb.hpp"
#include "copy.hpp"

static const std::string ROOT = "sdmc:/";
constexpr int ROWS = 33;

struct Entry { std::string name; bool dir; long long size; };

static char normalColor[40] = "\x1b[0m\x1b[48;2;0;0;128m\x1b[37;1m";  // set by applyColor
#define NORMAL normalColor
// Black, or deep blue where the background is black already.
#define SELECT (settings[LOOK_COLOR].value == 2 ? "\x1b[48;2;0;0;160m\x1b[37;1m" : "\x1b[40;37;1m")
#define DIM    "\x1b[38;2;192;192;192m"  // entries that are not selected
#define POPUP  "\x1b[46;37;1m"

// nullptr is a blank line between groups.
static const char* MENU[] = {
    "Browse SD Card", nullptr, "Librarian", "Install from network or card", nullptr,
    "Installed games", "Tools", nullptr, "Tickets", "Saves", nullptr,
    "Run MTP responder", "Run FTP server", "Run HTTP server", nullptr,
    "Activity log", "Shelf Settings", "Languages", "Exit"};
constexpr int MENU_SIZE = sizeof MENU / sizeof *MENU;

static void at(int row, int col) { printf("\x1b[%d;%dH", row, col); }

// Prints one of Shelf's own messages in the chosen language.
static void say(const std::string& text) { printf("%.74s", glyphs(tr(text)).c_str()); }

static std::string space(NcmStorageId id) {
    s64 free = 0, total = 0;
    if (R_FAILED(nsGetFreeSpaceSize(id, &free)) || R_FAILED(nsGetTotalSpaceSize(id, &total))) return "?";
    std::string left = formatSize(free), right = formatSize(total);
    size_t unit = left.rfind(' ');
    if (unit != std::string::npos && right.size() >= 3 && left.substr(unit) == right.substr(right.rfind(' '))) left.resize(unit);
    return left + "/" + right;
}

static TsSession temperature;
static bool hasTemperature = false;
static bool emummc = false;

// The session is not kept: deleting a network needs one with more rights.
static bool connected(NifmInternetConnectionType& type) {
    if (R_FAILED(nifmInitialize(NifmServiceType_User))) return false;
    NifmInternetConnectionStatus status;
    u32 strength = 0;
    bool ok = R_SUCCEEDED(nifmGetInternetConnectionStatus(&type, &strength, &status)) && status == NifmInternetConnectionStatus_Connected;
    nifmExit();
    return ok;
}

// Asks every two seconds.
static bool wifiConnected() {
    static u64 asked = 0;
    static bool wifi = false;
    if (asked && armTicksToNs(armGetSystemTick() - asked) < 2'000'000'000ULL) return wifi;
    asked = armGetSystemTick();
    NifmInternetConnectionType type;
    return wifi = connected(type) && type == NifmInternetConnectionType_WiFi;
}

static void frame(const std::string& name) {
    std::string title = glyphs(tr(name));
    fputs(NORMAL, stdout); printf("\x1b[2J");
    // The console font is code page 437: these bytes are the thin box lines.
    std::string line(78, '\xc4');
    for (int r = 2; r < 45; r++) { at(r, 1); printf("\xb3"); at(r, 80); printf("\xb3"); }
    at(1, 1); printf("\xda%s\xbf", line.c_str());
    at(5, 1); printf("\xc3%s\xb4", line.c_str());
    at(45, 1); printf("\xc0%s\xd9", line.c_str());

    u32 v = hosversionGet(), battery = 0;
    time_t now = time(NULL);
    char clock[32];
    strftime(clock, sizeof clock, "%Y-%m-%d %H:%M:%S", localtime(&now));
    at(1, 3); printf("Shelf: " VERSION " FW:%d.%d.%d%c", HOSVER_MAJOR(v), HOSVER_MINOR(v), HOSVER_MICRO(v), emummc ? 'E' : 'S');
    at(1, 60); printf("%s", clock);
    at(3, std::max(2, 40 - (int)title.size() / 2)); printf("%.74s", title.c_str());
    at(45, 3); printf("SD: %s\xc4\xc4NAND: %s", space(NcmStorageId_SdCard).c_str(), space(NcmStorageId_BuiltInUser).c_str());
    float degrees = 0;
    if (hasTemperature && R_SUCCEEDED(tsSessionGetTemperature(&temperature, &degrees))) { at(45, 60); printf("%.0f\xf8""C", degrees); }
    if (R_SUCCEEDED(psmGetBatteryChargePercentage(&battery))) {
        PsmChargerType charger = PsmChargerType_Unconnected;
        psmGetChargerType(&charger);
        std::string bar(6, ' ');
        if (charger != PsmChargerType_Unconnected) bar[2] = '+';
        int filled = std::min<int>(6, (battery * 6 + 50) / 100);
        const char* color = battery <= 15 ? "\x1b[48;2;220;0;0m" : battery <= 50 ? "\x1b[48;2;255;255;0m\x1b[30m" : "\x1b[48;2;0;220;0m";
        at(45, 64); printf(" %c|[%s%s%s%s} %u%%", wifiConnected() ? '\xf9' : ' ', color, bar.substr(0, filled).c_str(), NORMAL, bar.substr(filled).c_str(), battery);
    }
}

static void row(int r, const std::string& left, const std::string& right, bool selected) {
    std::string end = glyphs(right);
    int width = 76 - std::max<int>(12, end.size());
    at(r, 3);
    printf("%s%-*.*s%12s", selected ? SELECT : DIM, width, width, glyphs(left).c_str(), end.c_str()); fputs(NORMAL, stdout);
}

// A popup with a line around it, in the style of an old BIOS. The text is width wide, starting at col.
static void box(int top, int col, int width, const std::vector<std::string>& lines, int selected = -1, const std::string& title = "") {
    const std::string line(width, '\xc4');
    int r = top;
    auto edge = [&](char left, char right) { at(r++, col - 1); printf("%s" POPUP "%c%s%c%s", NORMAL, left, line.c_str(), right, NORMAL); };
    auto text = [&](const std::string& s, bool bar) {
        at(r++, col - 1);
        printf("%s" POPUP "\xb3%s%s  %-*.*s%s" POPUP "\xb3%s", NORMAL, NORMAL, bar ? SELECT : POPUP, width - 2, width - 2, glyphs(s).c_str(), NORMAL, NORMAL);
    };
    edge('\xda', '\xbf');
    if (!title.empty()) { text(title, false); edge('\xc3', '\xb4'); }
    for (int i = 0; i < (int)lines.size(); i++) text(lines[i], i == selected);
    edge('\xc0', '\xd9');
    if (settings[LOOK_COLOR].value == 2) return;  // a shadow does not show on black
    for (int i = top + 1; i < r; i++) { at(i, col + width + 1); printf("\x1b[40m %s", NORMAL); }
    at(r, col); printf("\x1b[40m%*s%s", width + 2, "", NORMAL);
}

static std::vector<Entry> list(const std::string& path, std::string& status) {
    std::vector<Entry> out;
    DIR* d = opendir(path.c_str());
    if (!d) { status = std::string("Cannot open: ") + strerror(errno); return out; }
    while (dirent* e = readdir(d))
    {
        struct stat st = {};
        bool dir = e->d_type == DT_DIR;
        if (!dir) stat((path + e->d_name).c_str(), &st);
        out.push_back({e->d_name, dir, (long long)st.st_size});
    }
    closedir(d);
    std::sort(out.begin(), out.end(), [](const Entry& a, const Entry& b) {
        return a.dir != b.dir ? a.dir : a.name < b.name;
    });
    return out;
}

// The console's split file is a folder marked as one file, holding parts named 00, 01 and so on.
static bool splitFat(const std::string& path) {
    struct stat st;
    if (stat(path.c_str(), &st)) return false;
    if ((u64)st.st_size != fatLimit) return true;  // already split, so it is bigger than one part
    std::string dir = path + ".split";
    if (mkdir(dir.c_str(), 0777)) return false;
    if (rename(path.c_str(), (dir + "/00").c_str())) { rmdir(dir.c_str()); return false; }
    return R_SUCCEEDED(fsdevSetConcatenationFileAttribute(dir.c_str())) && !rename(dir.c_str(), path.c_str());
}

// New presses, and up and down again and again while they are held. Timed, as some screens draw slower than others.
static u64 buttonsDown(const PadState& pad) {
    static u64 last = 0, next = 0;
    u64 held = padGetButtons(&pad) & (HidNpadButton_AnyUp | HidNpadButton_AnyDown);
    u64 now = armTicksToNs(armGetSystemTick()) / 1'000'000, again = 0;
    if (held != last) last = held, next = now + 350;
    else if (held && now >= next) again = held, next = std::max(next + 60, now);
    return padGetButtonsDown(&pad) | again;
}

#include "job.hpp"
#include "apps.hpp"
#include "saves.hpp"
#include "install.hpp"
#include "forwarder.hpp"
#include "move.hpp"
#include "verify.hpp"
#include "viewer.hpp"
#include "stream.hpp"
#include "dbi.hpp"
static std::string rightsHex(const FsRightsId& id);  // titles.hpp
#include "dump.hpp"
#include "titles.hpp"
#include "sources.hpp"
#include "gamecard.hpp"
#include "online.hpp"
#include "tools.hpp"
#include "ftpui.hpp"

static bool shown(int i) {
    if (!MENU[i]) return false;
    int which = i == 0 ? MENU_FILES : i == 5 ? MENU_APPS : i == 9 ? MENU_SAVES : i == 11 ? MENU_USB
              : i == 12 ? MENU_FTP : i == 13 ? MENU_HTTP : -1;
    return which < 0 || settings[which].value;
}
#include "usb.hpp"
#include "fileops.hpp"
#include "configui.hpp"

static void openConsole() {
    consoleInit(NULL);
    static u16 letters[256][16];
    ConsoleFont font = consoleGetDefault()->font;
    memcpy(letters, font.gfx, sizeof letters);
    addGlyphs(letters);
    font.gfx = letters;
    consoleSetFont(NULL, &font);
}
#include "egg.hpp"

int main(int argc, char** argv) {
    splitBig = splitFat;
    openConsole();
    nsInitialize();
    psmInitialize();
    if (R_SUCCEEDED(splInitialize())) {
        u64 type = 0;  // Atmosphere's emuMMC type, 0 on sysMMC
        emummc = R_SUCCEEDED(splGetConfig((SplConfigItem)65007, &type)) && type;
        splExit();
    }
    if (R_SUCCEEDED(tsInitialize())) hasTemperature = R_SUCCEEDED(tsOpenSession(&temperature, TsDeviceCode_LocationInternal));
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);

    bool browsing = false, confirm = false;
    std::string cwd = ROOT, status;
    std::vector<Entry> items;
    int sel = 0;
    Clipboard clip;
    std::set<std::string> marked;  // names in the current folder
    loadConfig("sdmc:/shelf/config.ini");
    applyColor();
    bool updated = offerUpdate(pad, argc > 0 ? argv[0] : "");

    while (!updated && appletMainLoop()) {
        padUpdate(&pad);
        u64 k = buttonsDown(pad);
        if (k & HidNpadButton_Plus) break;
        if (!browsing && konami(k)) { runEgg(pad); continue; }

        while (!browsing && !shown(sel)) sel = (sel + 1) % MENU_SIZE;
        int count = browsing ? (int)items.size() : MENU_SIZE;
        // The marked entries, or else the selected one.
        std::vector<std::string> targets(marked.begin(), marked.end());
        if (targets.empty() && browsing && count) targets.push_back(items[sel].name);
        if (confirm) {
            if (k & HidNpadButton_A) {
                int failed = 0;
                appletLockExit();
                for (const auto& n : targets) {
                    std::string path = cwd + n;
                    struct stat st;
                    if (!stat(path.c_str(), &st) && S_ISDIR(st.st_mode)) removeContents(path + "/");
                    failed += remove(path.c_str()) != 0;
                }
                appletUnlockExit();
                status = failed ? "Could not delete " + std::to_string(failed) : "Deleted";
                marked.clear();
                items = list(cwd, status);
                sel = std::max(0, std::min(sel, (int)items.size() - 1));
                confirm = false;
            } else if (k & HidNpadButton_B) confirm = false;
        } else {
            int step = (k & HidNpadButton_AnyDown) ? 1 : (k & HidNpadButton_AnyUp) ? -1 : 0;
            if (count && step) {
                status.clear();
                do sel = (sel + step + count) % count;
                while (!browsing && !shown(sel));
            }
            bool reload = false;
            if (k & HidNpadButton_A) {
                if (!browsing) {
                    if (sel == MENU_SIZE - 1) break;
                    if (sel == 0) { browsing = true; reload = true; }
                    else if (sel == 5) { if (!runApps(pad)) break; continue; }
                    else if (sel == 11) { if (!runUsb(pad)) break; continue; }
                    else if (sel == 9) { if (!runSaves(pad)) break; continue; }
                    else if (sel == 8) { if (!runTickets(pad)) break; continue; }
                    else if (sel == 12) { if (!runFtp(pad)) break; continue; }
                    else if (sel == 13) { if (!runHttp(pad)) break; continue; }
                    else if (sel == 16) { if (!runConfig(pad)) break; continue; }
                    else if (sel == 17) { pickLanguage(pad); continue; }
                    else if (sel == 6) { if (!runTools(pad)) break; continue; }
                    else if (sel == 15) { if (!runActivity(pad)) break; continue; }
                    else if (sel == 2) { if (!runBackend(pad)) break; continue; }
                    else if (sel == 3) {
                        int from = popupMenu(pad, {"From the network", "From the game card"});
                        if (from == 0 && !runNetwork(pad)) break;
                        if (from == 1 && !runCard(pad)) break;
                        continue;
                    }
                }
                else if (count && !items[sel].dir && isPackageName(items[sel].name)) {
                    if (!runInstall(pad, {cwd + items[sel].name})) break;
                    reload = true;  // the package may have been deleted
                    continue;
                }
                else if (count && items[sel].dir) { cwd += items[sel].name + "/"; reload = true; }
                else if (count && hasExt(items[sel].name, ".nro")) {
                    std::string path = cwd + items[sel].name;
                    if (envHasNextLoad() && R_SUCCEEDED(envSetNextLoad(path.c_str(), ("\"" + path + "\"").c_str()))) break;
                    status = "This loader cannot start another program.";
                }
                else if (count) {
                    std::string path = cwd + items[sel].name;
                    status.clear();
                    if (isImageName(path)) viewImage(pad, path, status);
                    else if (isArchiveName(path)) { status = "Press Y and choose Extract."; }
                    else if (looksBinary(path)) viewHex(pad, path, status);
                    else viewText(pad, path, status);
                    continue;
                }
            }
            if ((k & HidNpadButton_Y) && browsing) {
                bool quit = false;
                std::string result = fileActions(pad, cwd, targets, clip, quit);
                if (quit) break;
                marked.clear();
                status.clear();
                items = list(cwd, status);
                if (status.empty()) status = result;
                sel = std::max(0, std::min(sel, (int)items.size() - 1));
                count = items.size();
            }
            if ((k & HidNpadButton_B) && browsing) {
                if (cwd == ROOT) { browsing = false; sel = 0; }
                else { cwd = parentDir(cwd, ROOT); reload = true; }
            }
            if ((k & HidNpadButton_Minus) && browsing) {  // [Local sources] folders
                auto folders = configList("Local sources");
                std::vector<std::string> names = {"Search this folder...", "SD card root"};
                for (const auto& f : folders) names.push_back(f.first);
                int pick = popupMenu(pad, names);
                if (pick == 0) {
                    names.clear();
                    for (const auto& e : items) names.push_back(e.name);
                    status = searchNames(names, sel);
                } else if (pick > 0) {
                    cwd = pick > 1 ? folders[pick - 2].second : ROOT;
                    if (cwd.rfind(ROOT, 0) != 0) cwd = ROOT;
                    if (cwd.back() != '/') cwd += '/';
                    reload = true;
                }
            }
            if ((k & HidNpadButton_X) && browsing && count) confirm = true;
            if ((k & HidNpadButton_ZR) && browsing && count) {
                if (!marked.erase(items[sel].name)) marked.insert(items[sel].name);
                sel = (sel + 1) % count;
            }
            if ((k & HidNpadButton_ZL) && browsing) {
                if (marked.size() == items.size()) marked.clear();
                else for (const auto& e : items) marked.insert(e.name);
            }
            if (reload) { status.clear(); marked.clear(); items = list(cwd, status); sel = 0; }
        }

        if (!browsing) {
            frame("Main menu");
            int line = 7;
            bool gap = false;
            for (int i = 0; i < MENU_SIZE; i++)
                {
                    if (i == 0) line = 7, gap = false;
                    if (!MENU[i]) gap = true;
                    else if (shown(i)) {
                        if (gap && line > 7) line++;
                        gap = false;
                        row(line++, tr(MENU[i]), "", i == sel);
                    }
                }
            at(41, 4); say(status);
        } else {
            frame(cwd);
            int top = sel / ROWS * ROWS;
            for (int i = top; i < (int)items.size() && i < top + ROWS; i++)
                row(7 + i - top, (marked.count(items[i].name) ? "* " : "  ") + items[i].name + (items[i].dir ? "/" : ""),
                    items[i].dir ? "" : formatSize(items[i].size), i == sel);
            at(41, 4); say(status);
            at(42, 4); say("A open  B back  X delete  Y actions  ZR mark  ZL all  (-) jump  (+) exit");
            if (confirm) {
                box(18, 20, 40, {tr("Delete?"), targets.size() > 1 ? tr(std::to_string(targets.size()) + " marked items") : targets[0], tr("Folders go with everything inside."), tr("A - yes    B - no")});
            }
        }
        consoleUpdate(NULL);
    }
    if (hasTemperature) tsSessionClose(&temperature);
    tsExit();
    psmExit();
    nsExit();
    consoleExit(NULL);
}
