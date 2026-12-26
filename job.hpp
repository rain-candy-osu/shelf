#pragma once
#include <string>
#include <vector>
// Progress screen and hold-B-to-cancel for long work on the main thread.

static struct { std::string title; u64 done, total, start, drawn, held; bool cancelled; PadState pad; } job;

static void jobStart(const std::string& title, u64 total) {
    job.title = title;
    job.total = total;
    job.done = job.drawn = job.held = 0;
    job.start = armGetSystemTick();
    job.cancelled = false;
    padInitializeDefault(&job.pad);
}

static double secondsSince(u64 tick) { return armTicksToNs(armGetSystemTick() - tick) / 1e9; }

// Call after each chunk of work. False means stop and clean up.
static bool jobTick(size_t bytes) {
    job.done += bytes;
    if (job.cancelled) return false;
    padUpdate(&job.pad);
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
        job.drawn = armGetSystemTick();
        frame(job.title);
        at(7, 4);  printf("%s", progressText(job.done, job.total, secondsSince(job.start)).c_str());
        at(9, 4);  printf("%s of %s", formatSize(job.done).c_str(), formatSize(job.total).c_str());
        at(11, 4); printf("Do not close the app or remove the SD card.");
        at(42, 4); printf("Hold B to cancel");
        consoleUpdate(NULL);
    }
    return true;
}

// A small list to choose from. Returns the choice, or -1 when closed.
static int popupMenu(PadState& pad, const std::vector<std::string>& actions) {
    int sel = 0, count = actions.size();
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = padGetButtonsDown(&pad);
        if (k & (HidNpadButton_B | HidNpadButton_Plus)) break;
        if (k & HidNpadButton_AnyDown) sel = (sel + 1) % count;
        if (k & HidNpadButton_AnyUp) sel = (sel + count - 1) % count;
        if (k & HidNpadButton_A) return sel;
        for (int i = 0; i < count; i++) {
            at(14 + i, 20);
            printf("%s  %-38.38s", i == sel ? SELECT : POPUP, actions[i].c_str()); fputs(NORMAL, stdout);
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
        for (int i = 0; i < 6; i++) { at(18 + i, 14); printf(POPUP "  %-50.50s", lines[i].c_str()); fputs(NORMAL, stdout); }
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
        for (int i = 0; i < 6; i++) { at(18 + i, 14); printf(POPUP "  %-50.50s", lines[i].c_str()); fputs(NORMAL, stdout); }
        consoleUpdate(NULL);
    }
    return false;
}
