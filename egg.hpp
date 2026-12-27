#pragma once
// Shows the easter egg from snake.hpp. Included by main.cpp.
#include "snake.hpp"

static bool konami(u64 k) {
    static Konami code;
    int key = k & HidNpadButton_AnyUp ? UP : k & HidNpadButton_AnyDown ? DOWN : k & HidNpadButton_AnyLeft ? LEFT
            : k & HidNpadButton_AnyRight ? RIGHT : k & HidNpadButton_A ? 'A' : k & HidNpadButton_B ? 'B' : k ? 'x' : NO_TURN;
    return key != NO_TURN && code.press(key);
}

static void runEgg(PadState& pad) {
    PlFontData letters, symbols;
    SwConsole* sw = (SwConsole*)getDefaultConsoleRenderer();
    const u16* pixels = (const u16*)sw->fb.buf_linear;  // sw->pixels is only set while drawing
    if (!pixels || R_FAILED(plInitialize(PlServiceType_User))) return;
    if (R_FAILED(plGetSharedFontByType(&letters, PlSharedFontType_Standard)) || R_FAILED(plGetSharedFontByType(&symbols, PlSharedFontType_NintendoExt))) {
        plExit();
        return;
    }
    std::vector<u32> behind(CrashScreen::W * CrashScreen::H);
    for (int y = 0; y < CrashScreen::H; y++)
        for (int x = 0; x < CrashScreen::W; x++) {
            u32 p = pixels[y * (sw->fb.stride / 2) + x], r = p >> 11, g = p >> 5 & 63, b = p & 31;
            behind[y * CrashScreen::W + x] = RGBA8_MAXALPHA(r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2);
        }
    CrashScreen screen{Ttf(letters.address), Ttf(symbols.address),
                       {tr("The software was closed because an error occurred."), tr("The snake was closed because an error occurred."), "OK", tr("Exit")},
                       std::move(behind)};
    u32 style = hidGetNpadStyleSet(HidNpadIdType_No1);
    screen.controller = style & HidNpadStyleTag_NpadFullKey ? 0xE12C : style & HidNpadStyleTag_NpadJoyDual ? 0xE122 : 0xE121;

    consoleExit(NULL);
    Framebuffer fb;
    framebufferCreate(&fb, nwindowGetDefault(), CrashScreen::W, CrashScreen::H, PIXEL_FORMAT_RGBA_8888, 2);
    framebufferMakeLinear(&fb);
    u64 last = armGetSystemTick();
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = padGetButtonsDown(&pad), now = armGetSystemTick();
        int turn = k & HidNpadButton_AnyUp ? UP : k & HidNpadButton_AnyDown ? DOWN : k & HidNpadButton_AnyLeft ? LEFT
                 : k & HidNpadButton_AnyRight ? RIGHT : NO_TURN;
        if (!screen.update(std::min(0.05f, armTicksToNs(now - last) / 1e9f), k & HidNpadButton_A, turn, randomGet64())) break;
        last = now;
        u32 stride;
        u32* out = (u32*)framebufferBegin(&fb, &stride);
        screen.render(out, stride / 4);
        framebufferEnd(&fb);
    }
    framebufferClose(&fb);
    plExit();
    openConsole();
}
