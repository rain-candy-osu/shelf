#pragma once
// Things that need the internet: update check and clock sync. Included by main.cpp after sources.hpp.
#include <netdb.h>
#include <poll.h>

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
