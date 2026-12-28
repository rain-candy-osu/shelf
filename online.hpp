#pragma once
// Things that need the internet: update checks and clock sync. Included by main.cpp after sources.hpp.
#include <netdb.h>
#include <poll.h>
#include "update.hpp"

extern "C" TimeServiceType __nx_time_service_type;  // libnx picks the clock service with this

struct Network {
    bool ok;
    Network() {
        SocketInitConfig cfg = *socketGetDefaultInitConfig();
        ok = R_SUCCEEDED(socketInitialize(&cfg));
        if (ok) curl_global_init(CURL_GLOBAL_DEFAULT);
    }
    ~Network() {
        if (ok) curl_global_cleanup(), socketExit();
    }
};

// The list DBI uses too, unless dbi.config names another.
static std::string versionsUrl() {
    std::string text;
    if (FILE* f = fopen("sdmc:/switch/DBI/dbi.config", "r")) {
        text.resize(0x4000);
        text.resize(fread(&text[0], 1, text.size(), f));
        fclose(f);
    }
    std::string url = iniValue(text, "VersionsURL");
    return url.empty() ? "https://raw.githubusercontent.com/blawar/titledb/master/versions.txt" : url;
}

static std::vector<std::string> checkUpdates() {
    Network net;
    CURL* c = net.ok ? curl_easy_init() : nullptr;
    std::string body;
    bool ok = c && fetchText(c, versionsUrl(), body);
    curl_easy_cleanup(c);
    if (!ok) return {"Could not download the version list."};
    std::map<u64, u32> latest = latestVersions(body);

    std::vector<std::string> out;
    NsApplicationRecord records[32];
    s32 n = 0, offset = 0;
    while (R_SUCCEEDED(nsListApplicationRecord(records, 32, offset, &n)) && n > 0) {
        for (int i = 0; i < n; i++) {
            u64 id = records[i].application_id;
            std::vector<Meta> metas;
            if (!latest.count(id) || !readRecord(id, metas)) continue;
            u32 have = 0;
            for (const Meta& m : metas)
                if (m.type == NcmContentMetaType_Patch) have = std::max(have, m.version);
            if (latest[id] > have)
                out.push_back(gameName(id).substr(0, 46) + ": v" + std::to_string(have) + " -> v" + std::to_string(latest[id]));
        }
        offset += n;
    }
    if (out.empty()) out.push_back("Every installed title is up to date, as far as the list knows.");
    return out;
}

// Asks an NTP server for the time and sets the network clock from it.
static std::string syncClock() {
    Network net;
    if (!net.ok) return "No network.";
    addrinfo hints = {}, *found = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo("pool.ntp.org", "123", &hints, &found) || !found) return "Cannot find the time server.";
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    u8 packet[48] = {0x1b};  // version 3, client
    bool ok = fd >= 0 && sendto(fd, packet, sizeof packet, 0, found->ai_addr, found->ai_addrlen) == sizeof packet;
    pollfd p = {fd, POLLIN, 0};
    ok = ok && poll(&p, 1, 5000) == 1 && recv(fd, packet, sizeof packet, 0) == sizeof packet;
    if (fd >= 0) close(fd);
    freeaddrinfo(found);
    u64 seconds = (u64)packet[40] << 24 | packet[41] << 16 | packet[42] << 8 | packet[43];
    if (!ok || seconds < 2208988800ULL) return "The time server did not answer.";
    timeExit();
    __nx_time_service_type = TimeServiceType_System;
    Result rc = timeInitialize();
    if (R_SUCCEEDED(rc)) rc = timeSetCurrentTime(TimeType_NetworkSystemClock, seconds - 2208988800ULL);
    timeExit();
    __nx_time_service_type = TimeServiceType_User;
    timeInitialize();
    char text[96];
    snprintf(text, sizeof text, "The console refused the new time (0x%x).", rc);
    return R_FAILED(rc) ? text : "Clock set. It needs \"synchronize clock via internet\" turned on to show.";
}

// The newest release, or "" when that cannot be found out quickly. GitHub answers with the address of its page.
static std::string newestShelf() {
    Network net;
    CURL* c = net.ok ? curl_easy_init() : nullptr;
    if (!c) return "";
    std::string unused, version;
    request(c, std::string(RELEASES) + "/latest", unused);
    curl_easy_setopt(c, CURLOPT_NOBODY, 1L);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 5L);
    char* page = nullptr;
    if (!curl_easy_perform(c) && !curl_easy_getinfo(c, CURLINFO_REDIRECT_URL, &page) && page) version = releaseVersion(page);
    curl_easy_cleanup(c);
    return version;
}

static size_t saveChunk(char* data, size_t, size_t n, void* f) {
    return fwrite(data, 1, n, (FILE*)f) == n && jobTick(n) ? n : 0;
}

// Replaces the NRO at path with the one from a release. Returns an error or "".
static std::string downloadShelf(const std::string& version, const std::string& path) {
    Network net;
    CURL* c = net.ok ? curl_easy_init() : nullptr;
    if (!c) return "No network.";
    std::string partial = path + ".partial", unused;
    FILE* f = fopen(partial.c_str(), "wb");
    if (!f) { curl_easy_cleanup(c); return "Could not write to the SD card."; }
    request(c, std::string(RELEASES) + "/download/v" + version + "/shelf.nro", unused);
    curl_easy_setopt(c, CURLOPT_PROTOCOLS, (long)CURLPROTO_HTTPS);  // this file gets started, so nothing unencrypted
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, saveChunk);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, f);
    jobStart("Downloading Shelf " + version, 0);
    CURLcode rc = curl_easy_perform(c);
    curl_easy_cleanup(c);
    bool written = !ferror(f);
    written = fclose(f) == 0 && written;
    std::string error = job.cancelled ? "Cancelled." : !written ? "Could not write to the SD card."
                      : rc ? std::string("Download failed: ") + curl_easy_strerror(rc) + "."
                      : !wholeNro(partial) ? "The download is not a Switch program." : "";
    if (!error.empty()) { remove(partial.c_str()); return error; }
    appletLockExit();
    remove(path.c_str());
    bool ok = !rename(partial.c_str(), path.c_str());
    appletUnlockExit();
    return ok ? "" : "Could not write to the SD card.";
}

// Asks about a newer release when there is one. True when Shelf was replaced and has to close.
static bool offerUpdate(PadState& pad, std::string path) {
    NifmInternetConnectionType type;
    if (!settings[UPDATE_CHECK].value || !connected(type)) return false;
    frame("Main menu");
    at(41, 4); say("Checking for updates...");
    consoleUpdate(NULL);
    std::string version = newestShelf();
    if (!newerVersion(version, VERSION) || version == skipVersion) return false;

    padUpdate(&pad);  // a button still held from starting Shelf is not an answer
    int pick = popupMenu(pad, {"Update now", "Not now", "Skip this version"}, "Shelf " + version + " is out. You have " VERSION ".");
    if (pick == 2) {
        skipVersion = version;
        mkdir("sdmc:/shelf", 0777);
        saveConfig("sdmc:/shelf/config.ini");
    }
    if (pick != 0) return false;

    if (path.rfind(ROOT, 0) != 0 || !hasExt(path, ".nro")) path = ROOT + "switch/shelf.nro";
    std::string error = downloadShelf(version, path);
    if (error == "Cancelled.") return false;
    if (!error.empty()) { showNotice(pad, "Could not update Shelf.", error); return false; }
    if (!envHasNextLoad() || R_FAILED(envSetNextLoad(path.c_str(), ("\"" + path + "\"").c_str())))
        showNotice(pad, "Shelf is updated. Start it again.", "");
    return true;
}
