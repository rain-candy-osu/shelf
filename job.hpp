#pragma once
#include <string>
#include <vector>
// Progress screen and hold-B-to-cancel for long work on the main thread.

static struct { std::string title; u64 done, total, start, drawn, drawnDone, held; bool cancelled; PadState pad; } job;

static std::string failed(const char* what, Result rc) {
    char text[96];
    snprintf(text, sizeof text, "%s (0x%x).", what, rc);
    return text;
}

// The progress line and white bar at the bottom of the screen.
static void drawProgress(u64 done, u64 total, double seconds, double current) {
    at(41, 3); printf("%s", progressText(done, total, seconds, current).c_str());
    if (!total) return;
    int filled = done >= total ? 40 : (int)(40.0 * done / total);
    at(42, 3); printf("[\x1b[47m%*s%s%*s]", filled, "", NORMAL, 40 - filled, "");
}

// Green for what worked, red for what did not.
static void printResult(const std::string& line, int width) {
    bool ok = line.size() >= 10 && line.compare(line.size() - 10, 10, "Installed.") == 0;
    printf("%s%.*s%s", ok ? "\x1b[32;1m" : "\x1b[31;1m", width, glyphs(tr(line)).c_str(), NORMAL);
}

static void jobStart(const std::string& title, u64 total) {
    job.title = title;
    job.total = total;
    job.done = job.drawn = job.drawnDone = job.held = 0;
    job.start = armGetSystemTick();
    job.cancelled = false;
    padInitializeDefault(&job.pad);
}

static double secondsSince(u64 tick) { return armTicksToNs(armGetSystemTick() - tick) / 1e9; }

// The screen stays off until a button is pressed or screenOn() is called.
static bool dark = false;
static void screenOff() {
    dark = R_SUCCEEDED(lblInitialize());
    if (dark) lblSwitchBacklightOff(0);
}
static void screenOn() {
    if (dark) { lblSwitchBacklightOn(0); lblExit(); }
    dark = false;
}

// Call after each chunk of work. False means stop and clean up.
static bool jobTick(size_t bytes) {
    job.done += bytes;
    if (job.cancelled) return false;
    padUpdate(&job.pad);
    if (padGetButtonsDown(&job.pad)) screenOn();
    bool open = appletMainLoop();
    if (!(padGetButtons(&job.pad) & HidNpadButton_B)) job.held = 0;
    else if (!job.held) job.held = armGetSystemTick();
    if (!open || (job.held && secondsSince(job.held) >= 1.0)) {
        job.cancelled = true;
        // Wait for release, so the same press does not also act on the next screen.
        while (open && (padGetButtons(&job.pad) & HidNpadButton_B)) {
            svcSleepThread(20'000'000);
            padUpdate(&job.pad);
        }
        return false;
    }
    if (!job.drawn || secondsSince(job.drawn) >= 0.25) {
        double current = job.drawn ? (job.done - job.drawnDone) / secondsSince(job.drawn) : 0;
        job.drawn = armGetSystemTick();
        job.drawnDone = job.done;
        frame(job.title + " (hold B to cancel)");
        at(7, 4); say("Do not close the app or remove the SD card.");
        drawProgress(job.done, job.total, secondsSince(job.start), current);
        consoleUpdate(NULL);
    }
    return true;
}

// A small list to choose from. Returns the choice, or -1 when closed.
static int popupMenu(PadState& pad, const std::vector<std::string>& actions, const std::string& title = "") {
    int sel = 0, count = actions.size();
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = padGetButtonsDown(&pad);
        if (k & (HidNpadButton_B | HidNpadButton_Plus)) break;
        if (k & HidNpadButton_AnyDown) sel = (sel + 1) % count;
        if (k & HidNpadButton_AnyUp) sel = (sel + count - 1) % count;
        if (k & HidNpadButton_A) return sel;
        if (!title.empty()) for (int i = 0; i < 2; i++) { at(12 + i, 20); printf(POPUP "  %-38.38s", i ? "" : glyphs(tr(title)).c_str()); }
        for (int i = 0; i < count; i++) {
            at(14 + i, 20);
            printf("%s  %-38.38s", i == sel ? SELECT : POPUP, glyphs(tr(actions[i])).c_str()); fputs(NORMAL, stdout);
        }
        consoleUpdate(NULL);
    }
    return -1;
}

// A message with nothing to choose.
static void showNotice(PadState& pad, const std::string& message, const std::string& detail) {
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & (HidNpadButton_A | HidNpadButton_B | HidNpadButton_Plus)) break;
        const std::string lines[] = {"", message, detail, "", "A - OK", ""};
        for (int i = 0; i < 6; i++) { at(18 + i, 14); printf(POPUP "  %-50.50s", glyphs(tr(lines[i])).c_str()); fputs(NORMAL, stdout); }
        consoleUpdate(NULL);
    }
}

// Yes or no, for anything that cannot be undone.
static bool askYes(PadState& pad, const std::string& question, const std::string& detail) {
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = padGetButtonsDown(&pad);
        if (k & (HidNpadButton_B | HidNpadButton_Plus)) break;
        if (k & HidNpadButton_X) return true;
        const std::string lines[] = {"", question, detail, "", "X - yes    B - no", ""};
        for (int i = 0; i < 6; i++) { at(18 + i, 14); printf(POPUP "  %-50.50s", glyphs(tr(lines[i])).c_str()); fputs(NORMAL, stdout); }
        consoleUpdate(NULL);
    }
    return false;
}
