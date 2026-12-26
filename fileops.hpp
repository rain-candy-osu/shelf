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

static bool isArchiveName(const std::string& n) {
    for (const char* ext : {".zip", ".rar", ".7z", ".cbz", ".cbr", ".tar", ".tar.gz", ".tgz"})
        if (hasExt(n, ext)) return true;
    return false;
}

// Into a new folder named after the archive, which appears only when everything came out.
static std::string extractHere(const std::string& path) {
    std::string dir = path.substr(0, path.rfind('.')), partial = dir + ".partial";
    struct stat st;
    if (!stat(dir.c_str(), &st)) return "A folder with the archive's name is already there.";
    if (!stat(partial.c_str(), &st) || mkdir(partial.c_str(), 0777)) return "Remove the old .partial folder first.";
    appletLockExit();
    jobStart("Extracting", 0);
    std::string error = extractArchive(path, partial + "/", nullptr, jobTick);
    if (error.empty() && rename(partial.c_str(), dir.c_str())) error = "Could not rename the folder.";
    if (!error.empty()) { removeContents(partial + "/"); rmdir(partial.c_str()); }
    appletUnlockExit();
    return error.empty() ? "Extracted." : error;
}

// names are the marked entries, or the selected one. Empty in an empty folder. Returns the status line to show.
static std::string fileActions(PadState& pad, const std::string& cwd, const std::vector<std::string>& names, Clipboard& clip) {
    std::vector<std::string> actions;
    std::vector<std::string> packages;
    for (const auto& n : names) if (isPackageName(n)) packages.push_back(cwd + n);
    if (!names.empty()) actions = {"Copy", "Move"};
    bool file = false;
    struct stat st;
    if (names.size() == 1) {
        actions.push_back("Rename");
        file = !stat((cwd + names[0]).c_str(), &st) && !S_ISDIR(st.st_mode);
    }
    if (file) actions.insert(actions.end(), {"View as text", "View as hex"});
    if (file && isArchiveName(names[0])) actions.push_back("Extract");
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
    std::string text, name = names.empty() ? "" : names[0], status;
    if (chosen == "View as text") { viewText(pad, cwd + name, status); return status; }
    if (chosen == "View as hex") { viewHex(pad, cwd + name, status); return status; }
    if (chosen == "Extract") return extractHere(cwd + name);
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
