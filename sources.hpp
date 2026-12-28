#pragma once
// Installing from a PC running Librarian and from network sources.
// Included by main.cpp after install.hpp.
#include "backend.hpp"
#include "net.hpp"

struct Item { std::string name, url; bool dir; };

// Lists packages, lets the user mark some and installs them. `open` returns a stream for one item,
// `enter` lists a folder and may be null. Returns false when the user asked to quit the app.
static bool browsePackages(PadState& pad, const std::string& title, std::vector<Item> items,
                           const std::function<FILE*(const Item&)>& open,
                           const std::function<bool(const std::string&, std::vector<Item>&)>& enter = nullptr,
                           const std::function<void(const Item&, const std::string&)>& installed = nullptr) {
    int sel = 0;
    std::set<int> marked;
    std::vector<std::string> results;
    std::vector<std::vector<Item>> back;
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = buttonsDown(pad);
        if (k & HidNpadButton_Plus) return false;
        int count = items.size();
        if (k & HidNpadButton_B) {
            if (!results.empty()) results.clear();
            else if (!back.empty()) items = back.back(), back.pop_back(), sel = 0, marked.clear();
            else break;
            continue;
        }
        if (count && (k & HidNpadButton_AnyDown)) sel = (sel + 1) % count;
        if (count && (k & HidNpadButton_AnyUp)) sel = (sel + count - 1) % count;
        if (count && (k & HidNpadButton_ZR) && !items[sel].dir) {
            if (!marked.erase(sel)) marked.insert(sel);
            sel = (sel + 1) % count;
        }
        if (count && (k & HidNpadButton_A) && items[sel].dir && enter) {
            std::vector<Item> next;
            if (enter(items[sel].url, next)) back.push_back(items), items = next, sel = 0, marked.clear();
            else results = {"Could not open that folder."};
            continue;
        }
        if (count && (k & HidNpadButton_X)) {
            std::vector<Item> chosen;
            std::vector<std::string> names;
            for (int i : marked.empty() ? std::set<int>{sel} : marked)
                if (!items[i].dir) chosen.push_back(items[i]), names.push_back(items[i].name);
            if (chosen.empty()) continue;
            Results done;
            Asked asked = installAll(pad, names, [&](size_t i) { return open(chosen[i]); }, [&](size_t i) {
                std::string status = installStream(open(chosen[i]));
                if (installed) installed(chosen[i], status);
                return status;
            }, done);
            if (asked == Asked::Quit) return false;
            if (asked == Asked::Back) continue;
            results.clear();
            for (const auto& r : done) results.push_back(r.first.substr(0, 40) + ": " + r.second);
            marked.clear();
            continue;
        }

        frame(title);
        if (!results.empty()) {
            for (size_t i = 0; i < results.size() && i < ROWS; i++) { at(7 + i, 3); printResult(results[i], 76); }
            at(42, 4); say("B - back to the list");
        } else {
            int rows = ROWS, top = sel / rows * rows;
            for (int i = top; i < count && i < top + rows; i++)
                row(7 + i - top, (marked.count(i) ? "* " : "  ") + items[i].name + (items[i].dir ? "/" : ""), "", i == sel);
            if (!count) { at(7, 4); say("No packages there."); }
            at(42, 4); say("X - install, ZR - mark, B - back");
        }
        consoleUpdate(NULL);
    }
    return true;
}

static void waitScreen(const std::string& title, const std::string& line) {
    frame(title);
    at(7, 4); say(line);
    at(42, 4); say("B - cancel");
    consoleUpdate(NULL);
}

// Returns false when the user asked to quit the app.
// Moves exactly n bytes over USB. Unlike usbCommsRead/Write, B gives up on a computer that has gone quiet.
static bool usbMove(PadState& pad, bool write, u8* data, size_t n, bool& dead) {
    alignas(0x1000) static u8 buf[0x100000];
    Event* done = write ? usbCommsGetWriteCompletionEvent(0) : usbCommsGetReadCompletionEvent(0);
    while (n && !dead) {
        u32 part = std::min(n, sizeof buf), urb = 0, moved = 0;
        if (write) memcpy(buf, data, part);
        if (R_FAILED(write ? usbCommsWriteAsync(buf, part, &urb, 0) : usbCommsReadAsync(buf, part, &urb, 0))) return false;
        // Buttons are only looked at after a second of silence, so a running install keeps its own.
        for (int waited = 0; R_FAILED(eventWait(done, 100'000'000)); waited++) {
            if (waited < 10) continue;
            padUpdate(&pad);
            if (!appletMainLoop() || (padGetButtonsDown(&pad) & (HidNpadButton_B | HidNpadButton_Plus))) {
                dead = true;  // usbCommsExit cancels what is still pending
                return false;
            }
        }
        eventClear(done);
        if (R_FAILED(write ? usbCommsGetWriteResult(urb, &moved, 0) : usbCommsGetReadResult(urb, &moved, 0)) || !moved) return false;
        if (!write) memcpy(data, buf, moved);
        data += moved, n -= moved;
    }
    return !dead;
}

static bool runBackend(PadState& pad) {
    if (R_FAILED(usbCommsInitialize())) return true;
    usbCommsSetErrorHandling(false);
    Backend backend;
    bool dead = false;  // a transfer was given up, so the connection is unusable
    backend.send = [&](const void* data, size_t n) { return usbMove(pad, true, (u8*)data, n, dead); };
    backend.receive = [&](void* out, size_t n) { return usbMove(pad, false, (u8*)out, n, dead); };

    // Wait for the cable, so B still works while nothing is connected.
    bool connected = false, quit = false;
    while (!connected && appletMainLoop()) {
        padUpdate(&pad);
        u64 k = padGetButtonsDown(&pad);
        if (k & HidNpadButton_Plus) quit = true;
        if (k & (HidNpadButton_B | HidNpadButton_Plus)) break;
        UsbState state = UsbState_Detached;
        connected = R_SUCCEEDED(usbDsGetState(&state)) && state == UsbState_Configured;
        waitScreen("Librarian", "Connect USB and start Librarian on the computer.");
    }
    std::vector<std::string> names;
    if (connected) {
        waitScreen("Librarian", "Asking the computer for its list...");
        auto report = [&](const std::string& name, const std::string& result) {
            s64 sd = 0, system = 0;
            nsGetFreeSpaceSize(NcmStorageId_SdCard, &sd);
            nsGetFreeSpaceSize(NcmStorageId_BuiltInUser, &system);
            backend.report(sd, system, name, result);
        };
        if (backend.list(names)) {
            report("", "");
            std::vector<Item> items;
            for (const auto& n : names)
                if (isPackageName(n)) items.push_back({n, n, false});
            quit = !browsePackages(pad, "Librarian", items, [&](const Item& item) -> FILE* {
                // The protocol has no size query.
                std::string name = item.url;
                return openRange(SIZE_UNKNOWN, [&backend, name](uint64_t at, void* out, size_t n) {
                    return backend.read(name, at, out, n);
                });
            }, nullptr, [&](const Item& item, const std::string& status) { report(item.url, status); });
            backend.exit();
        } else if (!dead) {
            showNotice(pad, "The computer did not answer.", "Start Librarian and try again.");
        }
    }
    usbCommsExit();
    return !quit;
}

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

static bool fetchText(CURL* c, const std::string& url, std::string& body) {
    body.clear();
    request(c, url, body);
    return perform(c) == CURLE_OK;
}

static bool listServer(CURL* c, const std::string& type, const std::string& url, std::vector<Item>& out) {
    std::string body;
    out.clear();
    if (!fetchText(c, url, body)) return false;
    std::vector<Link> links;
    if (type == "URLList") links = urlList(body);
    else if (url.rfind("ftp", 0) == 0) {  // a Unix style listing: the name is the ninth field
        for (size_t at = 0, end; (end = body.find('\n', at)) != std::string::npos; at = end + 1) {
            std::string line = body.substr(at, end - at);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            size_t p = 0;
            for (int field = 0; field < 8 && p != std::string::npos; field++) p = line.find_first_not_of(' ', line.find(' ', p));
            if (p == std::string::npos) continue;
            std::string name = line.substr(p);
            if (name == "." || name == "..") continue;
            char* escaped = curl_easy_escape(c, name.c_str(), 0);
            bool dir = line[0] == 'd';
            if (escaped) links.push_back({name, url + escaped + (dir ? "/" : ""), dir});
            curl_free(escaped);
        }
    } else links = htmlLinks(body, url);
    for (const Link& l : links)
        if (l.dir || isPackageName(l.name)) out.push_back({l.name, l.url, l.dir});
    return true;
}

// Returns false when the user asked to quit the app.
static bool runNetwork(PadState& pad) {
    auto sources = configList("Network sources");  // DBI's format
    std::vector<std::string> names;
    for (const auto& s : sources) names.push_back(s.first);
    names.push_back("Type an address...");
    frame("Network install");
    at(7, 4); say("Sources are read from /shelf/sources.ini and dbi.config.");
    int pick = popupMenu(pad, names);
    if (pick < 0) return true;
    std::string type = "ApacheHTTP", url;
    if (pick < (int)sources.size()) {
        std::string value = sources[pick].second;
        size_t bar = value.find('|');
        type = bar == std::string::npos ? type : value.substr(0, bar);
        url = bar == std::string::npos ? value : value.substr(bar + 1);
    } else if (!typeText("Server address", "http://", url)) return true;
    if (type != "ApacheHTTP" && type != "URLList" && type != "FTP") type = "unsupported";
    if (type != "URLList" && !url.empty() && url.back() != '/') url += '/';

    Network net;  // before tick, which closes its connections first
    if (!net.ok) return true;
    CURL* c = curl_easy_init();
    NetTick tick(whileConnecting);
    jobStart("", 0);
    waitScreen("Network install", "Reading " + url);
    std::vector<Item> items;
    bool quit = false;
    if (type != "unsupported" && c && listServer(c, type, url, items)) {
        quit = !browsePackages(pad, "Network install", items, [&](const Item& item) -> FILE* {
            netLost = netGaveUp = false;
            u64 size = remoteSize(c, item.url);
            std::string from = item.url;
            if (!size) return nullptr;
            return openRange(size, [c, from](uint64_t at, void* out, size_t n) { return remoteRead(c, from, at, out, n); });
        }, [&](const std::string& folder, std::vector<Item>& out) {
            jobStart("", 0);
            waitScreen("Network install", "Reading " + folder);
            return listServer(c, type, folder, out);
        });
    } else if (!job.cancelled) {
        const char* why = type == "unsupported" ? "That kind of source is not supported." : "Could not read that server.";
        showNotice(pad, "Network install", why);
    }
    curl_easy_cleanup(c);
    return !quit;
}
