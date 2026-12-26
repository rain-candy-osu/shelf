#pragma once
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
