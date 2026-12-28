#pragma once
// Package listings and byte ranges from HTTP and FTP servers. Testable on a PC.
#include <curl/curl.h>
#include <unistd.h>
#include <chrono>
#include <cstring>
#include <string>
#include <vector>

struct Link { std::string name, url; bool dir; };

inline std::string urlDecode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size() && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) {
            out += (char)strtol(s.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        } else out += s[i];
    }
    return out;
}

inline std::string leafName(std::string url) {
    while (!url.empty() && url.back() == '/') url.pop_back();
    return urlDecode(url.substr(url.rfind('/') + 1));
}

// The links of a server's directory page. Only those below the page itself are kept.
inline std::vector<Link> htmlLinks(const std::string& page, const std::string& base) {
    std::vector<Link> out;
    size_t host = base.find('/', base.find("://") + 3);
    for (size_t at = page.find("href="); at != std::string::npos; at = page.find("href=", at)) {
        at += 5;
        char quote = page[at];
        if (quote != '"' && quote != '\'') continue;
        size_t end = page.find(quote, ++at);
        if (end == std::string::npos) break;
        std::string href = page.substr(at, end - at), url;
        for (size_t amp = 0; (amp = href.find("&amp;", amp)) != std::string::npos; amp++) href.erase(amp + 1, 4);
        if (href.empty() || href[0] == '?' || href[0] == '#') continue;
        if (href.find("://") != std::string::npos) url = href;
        else if (href[0] == '/') url = base.substr(0, host) + href;
        else url = base + (href.rfind("./", 0) == 0 ? href.substr(2) : href);
        if (url.size() <= base.size() || url.compare(0, base.size(), base) || url.find("/../") != std::string::npos) continue;
        out.push_back({leafName(url), url, url.back() == '/'});
    }
    return out;
}

// One URL per line, optionally followed by #name.
inline std::vector<Link> urlList(const std::string& text) {
    std::vector<Link> out;
    for (size_t at = 0, end; at < text.size(); at = end + 1) {
        end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.find("://") == std::string::npos) continue;
        size_t hash = line.find('#');
        std::string url = line.substr(0, hash);
        out.push_back({hash == std::string::npos ? leafName(url) : urlDecode(line.substr(hash + 1)), url, false});
    }
    return out;
}

inline size_t appendData(char* data, size_t, size_t n, void* out) {
    std::string& s = *(std::string*)out;
    if (s.size() + n > 0x800000) return 0;  // more than any listing or range we ask for
    s.append(data, n);
    return n;
}

// Set while someone is waiting for a download: called all the time, with true while the connection is lost.
// Returning false stops it. With this set, a lost connection is tried again instead of being an error.
inline bool (*netTick)(bool lost) = nullptr;
inline int netPatience = 120;  // seconds of trying again; only the tests change it
inline bool netLost = false, netGaveUp = false;
inline CURLM* netMulti = nullptr;  // keeps the connection open between requests

struct NetTick {
    explicit NetTick(bool (*tick)(bool)) { netTick = tick, netLost = netGaveUp = false, netMulti = curl_multi_init(); }
    ~NetTick() { netTick = nullptr; curl_multi_cleanup(netMulti); netMulti = nullptr; }
    NetTick(const NetTick&) = delete;
};

// curl_easy_perform, but with netTick called often enough to notice a short press of a button.
// curl's own progress callback comes only once a second while nothing arrives.
inline CURLcode perform(CURL* c) {
    if (!netTick || !netMulti) return curl_easy_perform(c);
    if (curl_multi_add_handle(netMulti, c)) return CURLE_FAILED_INIT;
    CURLcode rc = CURLE_RECV_ERROR;
    for (int running = 1; running;) {
        if (curl_multi_perform(netMulti, &running)) break;
        curl_off_t got = 0;
        curl_easy_getinfo(c, CURLINFO_SIZE_DOWNLOAD_T, &got);
        if (got > 0) netLost = false;
        if (!netTick(netLost)) { rc = CURLE_ABORTED_BY_CALLBACK; break; }
        if (running) curl_multi_poll(netMulti, nullptr, 0, 50, nullptr);
    }
    int left;
    while (CURLMsg* m = curl_multi_info_read(netMulti, &left))
        if (m->msg == CURLMSG_DONE && rc != CURLE_ABORTED_BY_CALLBACK) rc = m->data.result;
    curl_multi_remove_handle(netMulti, c);
    return rc;
}

inline CURL* request(CURL* c, const std::string& url, std::string& body) {
    curl_easy_reset(c);
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, appendData);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "http,https,ftp");
#else
    curl_easy_setopt(c, CURLOPT_PROTOCOLS, (long)(CURLPROTO_HTTP | CURLPROTO_HTTPS | CURLPROTO_FTP));
#endif
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 15L);
    return c;
}

inline bool connectionLost(CURLcode rc) {
    switch (rc) {
        case CURLE_COULDNT_RESOLVE_HOST: case CURLE_COULDNT_CONNECT: case CURLE_OPERATION_TIMEDOUT: case CURLE_PARTIAL_FILE:
        case CURLE_SEND_ERROR: case CURLE_RECV_ERROR: case CURLE_GOT_NOTHING: case CURLE_SSL_CONNECT_ERROR: return true;
        default: return false;
    }
}

// Runs a prepared request, and again for as long as netPatience if the connection is lost.
inline CURLcode keepTrying(CURL* c, std::string& body) {
    using Clock = std::chrono::steady_clock;
    Clock::time_point since;
    if (netTick && netGaveUp) return CURLE_COULDNT_CONNECT;  // do not wait all over again for the same package
    for (bool first = true;; first = false) {
        body.clear();
        CURLcode rc = perform(c);
        if (!netTick) return rc;
        if (!connectionLost(rc)) {
            if (!rc) netTick(netLost = false);
            return rc;
        }
        if (first) since = Clock::now();
        netLost = true;
        for (int i = 0; i < 20; i++) {
            if (!netTick(true)) return CURLE_ABORTED_BY_CALLBACK;
            usleep(50000);
        }
        if (Clock::now() - since > std::chrono::seconds(netPatience)) { netGaveUp = true; return rc; }
    }
}

// The size of the file, or 0.
inline uint64_t remoteSize(CURL* c, const std::string& url) {
    std::string body;
    request(c, url, body);
    curl_easy_setopt(c, CURLOPT_NOBODY, 1L);
    curl_off_t size = -1;
    if (keepTrying(c, body) || curl_easy_getinfo(c, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &size) || size < 0) return 0;
    return size;
}

inline bool remoteRead(CURL* c, const std::string& url, uint64_t offset, void* out, size_t n) {
    std::string body;
    request(c, url, body);
    std::string range = std::to_string(offset) + "-" + std::to_string(offset + n - 1);
    curl_easy_setopt(c, CURLOPT_RANGE, range.c_str());
    // A server that ignores ranges sends the whole file, which appendData cuts off and is refused here.
    if (keepTrying(c, body) || body.size() != n) return false;
    memcpy(out, body.data(), n);
    return true;
}
