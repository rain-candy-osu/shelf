#pragma once
// Text, hex and image viewers. Included by main.cpp before fileops.hpp.
#include <png.h>
#include <cstring>
#include <turbojpeg.h>
#include "text.hpp"

static bool typeText(const char* title, const std::string& initial, std::string& out) {
    SwkbdConfig kbd;
    char text[512] = {};
    if (R_FAILED(swkbdCreate(&kbd, 0))) return false;
    swkbdConfigMakePresetDefault(&kbd);
    swkbdConfigSetHeaderText(&kbd, tr(title).c_str());
    swkbdConfigSetInitialText(&kbd, initial.c_str());
    swkbdConfigSetStringLenMax(&kbd, sizeof text - 1);
    Result rc = swkbdShow(&kbd, text, sizeof text);
    swkbdClose(&kbd);
    out = text;
    return R_SUCCEEDED(rc);
}

// Asks for a text and moves sel to the next name with it. Returns the status line.
static std::string searchNames(const std::vector<std::string>& names, int& sel) {
    static std::string last;  // offered again, so the same search goes on to the next match
    std::string text;
    if (!typeText("Search", last, text) || text.empty()) return "";
    Match m = findMatch(names, text, text == last ? sel + 1 : sel);
    last = text;
    if (!m.total) return "Nothing here has that in its name.";
    sel = m.at;
    return "Match " + std::to_string(m.nth) + " of " + std::to_string(m.total) + "." + (m.total > 1 ? " Search again for the next one." : "");
}

constexpr size_t TEXT_MAX = 1 << 20;

static bool looksBinary(const std::string& path) {
    char buf[1024];
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    return memchr(buf, 0, n);
}

// Writes next to the file first, so a failed write leaves the original.
static bool saveText(const std::string& path, const std::string& text) {
    std::string tmp = path + ".partial";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    ok = fclose(f) == 0 && ok;
    ok = ok && (remove(path.c_str()) == 0) && rename(tmp.c_str(), path.c_str()) == 0;
    if (!ok && access(path.c_str(), F_OK) == 0) remove(tmp.c_str());
    return ok;
}

static void viewText(PadState& pad, const std::string& path, std::string& status) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) { status = "Cannot open the file."; return; }
    std::string text(TEXT_MAX + 1, 0);
    text.resize(fread(&text[0], 1, text.size(), f));
    fclose(f);
    if (text.size() > TEXT_MAX) { status = "Too big for the text viewer. Use Y, View as hex."; return; }
    std::vector<std::string> lines = splitLines(text);

    int sel = 0, top = 0, left = 0;
    bool changed = false, leaving = false;
    std::string note;
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = buttonsDown(pad);
        if (leaving) {
            if (k & HidNpadButton_X) {
                if (saveText(path, joinLines(lines))) return;
                note = "Could not save.", leaving = false;
            }
            if (k & HidNpadButton_Y) return;
            if (k & HidNpadButton_B) leaving = false;
        } else {
            if (k & (HidNpadButton_B | HidNpadButton_Plus)) {
                if (!changed) return;
                leaving = true;
            }
            int count = lines.size();
            if (k & HidNpadButton_AnyDown) sel = std::min(sel + 1, count - 1);
            if (k & HidNpadButton_AnyUp) sel = std::max(sel - 1, 0);
            if (k & HidNpadButton_R) sel = std::min(sel + ROWS, count - 1);
            if (k & HidNpadButton_L) sel = std::max(sel - ROWS, 0);
            if (k & HidNpadButton_AnyRight) left += 40;
            if (k & HidNpadButton_AnyLeft) left = std::max(0, left - 40);
            std::string typed;
            if (k & HidNpadButton_A) {
                bool cr = !lines[sel].empty() && lines[sel].back() == '\r';
                std::string old = lines[sel].substr(0, lines[sel].size() - cr);
                if (old.size() > 500) note = "That line is too long to edit.";
                else if (typeText("Edit line", old, typed)) lines[sel] = typed + (cr ? "\r" : ""), changed = true;
            }
            if (k & HidNpadButton_X) lines.insert(lines.begin() + ++sel, ""), changed = true;
            if ((k & HidNpadButton_Y) && lines.size() > 1) {
                lines.erase(lines.begin() + sel);
                sel = std::min(sel, (int)lines.size() - 1);
                changed = true;
            }
        }
        if (sel < top) top = sel;
        if (sel >= top + ROWS) top = sel - ROWS + 1;
        frame(path);
        for (int i = top; i < (int)lines.size() && i < top + ROWS; i++) {
            std::string shown = printable(lines[i]);
            at(7 + i - top, 3);
            printf("%s%-76.76s", i == sel ? SELECT : NORMAL, (int)shown.size() > left ? shown.c_str() + left : "");
            fputs(NORMAL, stdout);
        }
        at(41, 4); say(note);
        at(42, 4); say(leaving ? "Unsaved changes: X - save, Y - discard, B - keep editing" : "A edit line  X new line  Y delete line  L/R page  B back");
        consoleUpdate(NULL);
    }
}

static void viewHex(PadState& pad, const std::string& path, std::string& status) {
    struct stat st;
    if (stat(path.c_str(), &st)) { status = "Cannot open the file."; return; }
    long long rows = (st.st_size + 15) / 16, sel = 0, top = 0;
    std::string note;
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = buttonsDown(pad);
        if (k & (HidNpadButton_B | HidNpadButton_Plus)) return;
        if (k & HidNpadButton_AnyDown) sel++;
        if (k & HidNpadButton_AnyUp) sel--;
        if (k & HidNpadButton_R) sel += ROWS;
        if (k & HidNpadButton_L) sel -= ROWS;
        if (k & HidNpadButton_ZR) sel = rows - 1;
        if (k & HidNpadButton_ZL) sel = 0;
        sel = std::max(0LL, std::min(sel, rows - 1));
        if (sel < top) top = sel;
        if (sel >= top + ROWS) top = sel - ROWS + 1;

        u8 page[ROWS * 16];
        size_t got = 0;
        if (FILE* f = fopen(path.c_str(), "rb")) {
            if (!fseeko(f, top * 16, SEEK_SET)) got = fread(page, 1, sizeof page, f);
            fclose(f);
        }
        if ((k & HidNpadButton_A) && rows) {
            size_t at = (sel - top) * 16, n = std::min<size_t>(16, got - at);
            std::string old, typed;
            char byte[4];
            for (size_t i = 0; i < n; i++) snprintf(byte, sizeof byte, "%02X ", page[at + i]), old += byte;
            std::vector<uint8_t> bytes;
            if (typeText("New bytes for this row (same count)", old, typed)) {
                FILE* f = parseHex(typed, bytes) && bytes.size() == n ? fopen(path.c_str(), "r+b") : nullptr;
                bool ok = f && !fseeko(f, sel * 16, SEEK_SET) && fwrite(bytes.data(), 1, n, f) == n;
                if (f) ok = fclose(f) == 0 && ok;
                note = ok ? "Written." : "Not changed: enter the same number of hex bytes.";
                if (ok) memcpy(page + at, bytes.data(), n);
            }
        }
        frame(path);
        for (long long i = top; i < rows && i < top + ROWS; i++) {
            size_t at_ = (i - top) * 16;
            if (at_ >= got) break;
            at(7 + i - top, 3);
            printf("%s%-76s", i == sel ? SELECT : NORMAL, hexRow(i * 16, page + at_, std::min<size_t>(16, got - at_)).c_str());
            fputs(NORMAL, stdout);
        }
        at(41, 4); say(note);
        at(42, 4); say("A edit row (writes at once)  L/R page  ZL/ZR start/end  B back");
        consoleUpdate(NULL);
    }
}

constexpr int SCREEN_W = 1280, SCREEN_H = 720;

// RGBA pixels of a PNG or JPEG file.
static bool decodeImage(const std::string& path, std::vector<u8>& pixels, int& w, int& h) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    std::vector<u8> data(8 << 20);
    data.resize(fread(data.data(), 1, data.size(), f));
    bool whole = feof(f);
    fclose(f);
    if (!whole || data.empty()) return false;
    if (hasExt(path, ".png")) {
        png_image image = {};
        image.version = PNG_IMAGE_VERSION;
        if (!png_image_begin_read_from_memory(&image, data.data(), data.size())) return false;
        image.format = PNG_FORMAT_RGBA;
        if ((u64)image.width * image.height > 4096 * 4096) { png_image_free(&image); return false; }
        w = image.width, h = image.height;
        pixels.resize(PNG_IMAGE_SIZE(image));
        return png_image_finish_read(&image, NULL, pixels.data(), 0, NULL);
    }
    tjhandle tj = tjInitDecompress();
    int sub, space;
    bool ok = tj && !tjDecompressHeader3(tj, data.data(), data.size(), &w, &h, &sub, &space) && (u64)w * h <= 4096 * 4096;
    if (ok) {
        pixels.resize((size_t)w * h * 4);
        ok = !tjDecompress2(tj, data.data(), data.size(), pixels.data(), w, 0, h, TJPF_RGBA, 0);
    }
    if (tj) tjDestroy(tj);
    return ok;
}

static bool isImageName(const std::string& n) { return hasExt(n, ".jpg") || hasExt(n, ".jpeg") || hasExt(n, ".png"); }

static void viewImage(PadState& pad, const std::string& path, std::string& status) {
    std::vector<u8> pixels;
    int w = 0, h = 0;
    if (!decodeImage(path, pixels, w, h) || w <= 0 || h <= 0) { status = "Cannot show this image."; return; }
    double scale = std::min({1.0, (double)SCREEN_W / w, (double)SCREEN_H / h});
    int sw_ = std::max(1, (int)(w * scale)), sh = std::max(1, (int)(h * scale));
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & (HidNpadButton_A | HidNpadButton_B | HidNpadButton_Plus)) return;
        fputs("\x1b[0m\x1b[2J", stdout);
        SwConsole* sw = (SwConsole*)getDefaultConsoleRenderer();
        if (sw->pixels)
            for (int y = 0; y < sh; y++)
                for (int x = 0; x < sw_; x++) {
                    const u8* p = &pixels[((size_t)(y * h / sh) * w + x * w / sw_) * 4];
                    sw->pixels[((SCREEN_H - sh) / 2 + y) * sw->stride + (SCREEN_W - sw_) / 2 + x] = RGB565_FROM_RGB8(p[0], p[1], p[2]);
                }
        consoleUpdate(NULL);
    }
}
