#pragma once
#include <string>
#include <vector>
// Progress screen and hold-B-to-cancel for long work on the main thread.

static struct { std::string title; u64 done, total, start, drawn, drawnDone, held; bool cancelled, lost; PadState pad; } job;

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
    job.cancelled = job.lost = false;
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

static void cancelJob(bool open) {
    job.cancelled = true;
    // Wait for release, so the same press does not also act on the next screen.
    while (open && (padGetButtons(&job.pad) & HidNpadButton_B)) {
        svcSleepThread(20'000'000);
        padUpdate(&job.pad);
    }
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
        cancelJob(open);
        return false;
    }
    if (!job.drawn || secondsSince(job.drawn) >= 0.25) {
        double current = job.drawn ? (job.done - job.drawnDone) / secondsSince(job.drawn) : 0;
        job.drawn = armGetSystemTick();
        job.drawnDone = job.done;
        frame(job.title + " (hold B to cancel)");
        at(7, 4); say("Do not close the app or remove the SD card.");
        if (job.lost) { at(9, 4); say("Connection lost. Trying again..."); }
        drawProgress(job.done, job.total, secondsSince(job.start), current);
        consoleUpdate(NULL);
    }
    return true;
}

// For netTick. Without a job title there is no progress screen, and pressing B is enough to cancel.
static bool whileConnecting(bool lost) {
    static u64 last = 0;
    bool news = lost && !job.lost;
    job.lost = lost;
    if (!news && secondsSince(last) < 0.05) return !job.cancelled;
    last = armGetSystemTick();
    if (!job.title.empty()) return jobTick(0);
    if (news) { at(9, 4); say("Connection lost. Trying again..."); consoleUpdate(NULL); }
    padUpdate(&job.pad);
    bool open = appletMainLoop();
    if (!open || (padGetButtonsDown(&job.pad) & HidNpadButton_B)) cancelJob(open);
    return !job.cancelled;
}

// A small list to choose from. Returns the choice, or -1 when closed.
static int popupMenu(PadState& pad, const std::vector<std::string>& actions, const std::string& title = "") {
    int sel = 0, count = actions.size();
    std::vector<std::string> lines;
    for (const auto& a : actions) lines.push_back(tr(a));
    // Long lists start higher up, so they end on the screen.
    int height = count + (title.empty() ? 2 : 4), top = std::max(1, std::min(13, 44 - height));
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = buttonsDown(pad);
        if (k & (HidNpadButton_B | HidNpadButton_Plus)) break;
        if (k & HidNpadButton_AnyDown) sel = (sel + 1) % count;
        if (k & HidNpadButton_AnyUp) sel = (sel + count - 1) % count;
        if (k & HidNpadButton_A) return sel;
        box(top, 20, 40, lines, sel, tr(title));
        consoleUpdate(NULL);
    }
    return -1;
}

// A message with nothing to choose.
static void showNotice(PadState& pad, const std::string& message, const std::string& detail) {
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & (HidNpadButton_A | HidNpadButton_B | HidNpadButton_Plus)) break;
        box(18, 14, 52, {tr(message), tr(detail), "", tr("A - OK")});
        consoleUpdate(NULL);
    }
}

// Yes or no, for anything that cannot be undone.
static bool askYes(PadState& pad, const std::string& question, const std::string& detail, const std::string& more = "") {
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = padGetButtonsDown(&pad);
        if (k & (HidNpadButton_B | HidNpadButton_Plus)) break;
        if (k & HidNpadButton_X) return true;
        std::vector<std::string> lines = {tr(question), tr(detail), "", tr("X - yes    B - no")};
        if (!more.empty()) lines.insert(lines.begin() + 2, tr(more));
        box(18, 14, 52, lines);
        consoleUpdate(NULL);
    }
    return false;
}
