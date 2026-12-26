#pragma once
// Actions popup for the file browser. Included by main.cpp after saves.hpp.

struct Clipboard { std::vector<std::string> paths; bool move = false; };

static bool askName(const char* title, const std::string& initial, std::string& out) {
    SwkbdConfig kbd;
    char text[256] = {};
    if (R_FAILED(swkbdCreate(&kbd, 0))) return false;
    swkbdConfigMakePresetDefault(&kbd);
    swkbdConfigSetHeaderText(&kbd, title);
    swkbdConfigSetInitialText(&kbd, initial.c_str());
    Result rc = swkbdShow(&kbd, text, sizeof text);
    swkbdClose(&kbd);
    out = text;
    return R_SUCCEEDED(rc) && !out.empty() && out != "." && out != ".."
        && out.find_first_of("\\/:*?\"<>|") == std::string::npos;
}

// names are the marked entries, or the selected one. Empty in an empty folder. Returns the status line to show.
static std::string fileActions(PadState& pad, const std::string& cwd, const std::vector<std::string>& names, Clipboard& clip) {
    std::vector<std::string> actions;
    std::vector<std::string> packages;
    for (const auto& n : names) if (isPackageName(n)) packages.push_back(cwd + n);
    if (!names.empty()) actions = {"Copy", "Move"};
    if (names.size() == 1) actions.push_back("Rename");
    if (packages.size() > 1) actions.push_back("Install marked");
    if (!clip.paths.empty()) actions.push_back("Paste here");
    actions.push_back("New folder");

    int sel = 0, count = actions.size();
    std::string chosen;
    while (chosen.empty() && appletMainLoop()) {
        padUpdate(&pad);
        u64 k = padGetButtonsDown(&pad);
        if (k & (HidNpadButton_B | HidNpadButton_Plus)) return "";
        if (k & HidNpadButton_AnyDown) sel = (sel + 1) % count;
        if (k & HidNpadButton_AnyUp) sel = (sel + count - 1) % count;
        if (k & HidNpadButton_A) chosen = actions[sel];
        for (int i = 0; i < count; i++) {
            at(14 + i, 25);
            printf("%s  %-26s", i == sel ? SELECT : POPUP, actions[i].c_str()); fputs(NORMAL, stdout);
        }
        consoleUpdate(NULL);
    }

    if (chosen == "Copy" || chosen == "Move") {
        clip = {{}, chosen == "Move"};
        for (const auto& n : names) clip.paths.push_back(cwd + n);
        return "Open the destination, then press Y and choose Paste here.";
    }
    if (chosen == "Paste here") {
        appletLockExit();
        long long total = 0;
        if (!clip.move) for (const auto& p : clip.paths) total += treeSize(p);
        jobStart("Copying", total);
        if (!clip.move) copyTick = jobTick;
        size_t ok = 0;
        std::string error;
        for (const auto& p : clip.paths) {
            error = paste(p, cwd, clip.move);
            if (!error.empty()) break;  // stop at the first problem
            ok++;
        }
        copyTick = nullptr;
        appletUnlockExit();
        if (job.cancelled) error = "Cancelled.";
        std::string count = std::to_string(ok) + " of " + std::to_string(clip.paths.size()) + " done. ";
        if (clip.move) clip.paths.erase(clip.paths.begin(), clip.paths.begin() + ok);  // keep the rest for a retry
        return count + error;
    }
    if (chosen == "Install marked") {
        runInstallMany(pad, packages);
        return "";
    }
    std::string text, name = names.empty() ? "" : names[0];
    if (chosen == "Rename") {
        if (!askName("New name", name, text)) return "Not renamed.";
        return rename((cwd + name).c_str(), (cwd + text).c_str()) ? "Rename failed. Is the name taken?" : "Renamed.";
    }
    if (chosen == "New folder") {
        if (!askName("Folder name", "", text)) return "No folder created.";
        return mkdir((cwd + text).c_str(), 0777) ? "Could not create it. Is the name taken?" : "Folder created.";
    }
    return "";
}
