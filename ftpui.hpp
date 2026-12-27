#pragma once
// FTP and HTTP screen. The server only runs while this screen is open. Included by main.cpp after frame().
#include "ftp.hpp"
#include "http.hpp"

// Returns false when the user asked to quit the app.
static bool runServer(PadState& pad, FtpServer& server, const std::string& scheme, int port) {
    SocketInitConfig cfg = *socketGetDefaultInitConfig();
    cfg.num_bsd_sessions = 12;  // one per thread that can be inside a socket call
    // A closed connection holds its socket memory for half a minute, so start each one small (it still grows).
    // shortcut: a client that opens hundreds of files in that time still gets cut off.
    cfg.sb_efficiency = 8;
    cfg.tcp_tx_buf_size = cfg.tcp_rx_buf_size = 0x4000;
    bool net = R_SUCCEEDED(socketInitialize(&cfg));
    bool nifm = R_SUCCEEDED(nifmInitialize(NifmServiceType_User));

    char password[256];
    snprintf(password, sizeof password, "%06u", (unsigned)(randomGet64() % 1000000));  // new each time
    if (settings[FTP_FIXED].value && ftpPassword.size() >= 6) snprintf(password, sizeof password, "%s", ftpPassword.c_str());
    mkdir("sdmc:/shelf", 0777);
    server.logFile = "sdmc:/shelf/" + scheme + ".log";
    remove(server.logFile.c_str());  // one log per session
    bool started = net && server.start(port, "sdmc:", password);
    appletLockExit();
    appletSetMediaPlaybackState(true);  // no auto-sleep

    bool quit = false;
    u64 seenTick = armGetSystemTick();
    long long seenDone = 0;
    double current = 0;
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = padGetButtonsDown(&pad);
        if (k & HidNpadButton_Plus) { quit = true; break; }
        if (k & HidNpadButton_B) break;

        u32 ip = 0;
        if (nifm) nifmGetCurrentIpAddress(&ip);
        frame(scheme == "ftp" ? "FTP server" : "HTTP server (read-only)");
        if (!started) { at(7, 4); say("Could not start the server."); }
        else if (!ip) { at(7, 4); say("No network. Connect to Wi-Fi."); }
        else {
            at(7, 4); printf("%s %s://%u.%u.%u.%u:%d", glyphs(column(tr("Address"), 12)).c_str(), scheme.c_str(), ip & 255, (ip >> 8) & 255, (ip >> 16) & 255, ip >> 24, port);
            at(8, 4); say(column(tr("User"), 12) + " shelf");
            at(9, 4); printf("%s %s", glyphs(column(tr("Password"), 12)).c_str(), password);
            at(10, 4); say("Not encrypted: use only on a network you trust.");
        }
        int line = 12;
        for (const auto& l : server.log()) { at(line++, 4); printf("%.74s", glyphs(l).c_str()); }
        FtpServer::Progress p = server.progress();
        if (!p.running || p.done < seenDone) seenDone = 0, current = 0, seenTick = armGetSystemTick();
        if (p.running) {
            if (secondsSince(seenTick) >= 0.5) {
                current = (p.done - seenDone) / secondsSince(seenTick);
                seenDone = p.done;
                seenTick = armGetSystemTick();
            }
            if (p.total) drawProgress(p.done, p.total, p.seconds, current);
            else { at(41, 3); printf("%s, %.1f MB/sec", progressText(p.done, 0, 0, 0).c_str(), current / (1 << 20)); }
        }
        at(43, 4); say("B - stop and go back, (+) - exit");
        consoleUpdate(NULL);
    }

    server.stop();
    if (nifm) nifmExit();
    if (net) socketExit();
    appletSetMediaPlaybackState(false);
    appletUnlockExit();
    return !quit;
}

static bool runFtp(PadState& pad) {
    FtpServer server;
    return runServer(pad, server, "ftp", atoi(settings[FTP_PORT].choices[settings[FTP_PORT].value]));
}

static bool runHttp(PadState& pad) {
    HttpServer server;
    return runServer(pad, server, "http", 8080);
}
