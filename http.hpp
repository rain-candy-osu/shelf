#pragma once
// Read-only web server for the SD card, on the FTP server's sockets and threads. Testable on a PC.
#include "ftp.hpp"
#include "net.hpp"
#include "paths.hpp"

inline std::string base64(const std::string& in) {
    static const char ABC[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < in.size(); i += 3) {
        uint32_t v = 0;
        for (size_t j = 0; j < 3; j++) v = v << 8 | (i + j < in.size() ? (unsigned char)in[i + j] : 0);
        for (size_t j = 0; j < 4; j++) out += i + j > in.size() ? '=' : ABC[v >> (18 - 6 * j) & 63];
    }
    return out;
}

class HttpServer : public FtpServer {
    // The value of one request header, or "".
    static std::string header(const std::string& request, const std::string& name) {
        for (size_t at = request.find("\r\n"); at != std::string::npos; at = request.find("\r\n", at)) {
            at += 2;
            if (strncasecmp(request.c_str() + at, (name + ":").c_str(), name.size() + 1)) continue;
            size_t from = request.find_first_not_of(' ', at + name.size() + 1);
            return request.substr(from, request.find("\r\n", from) - from);
        }
        return "";
    }

    bool head(int fd, const std::string& status, const std::string& type, long long length, const std::string& extra = "") {
        std::string text = "HTTP/1.1 " + status + "\r\nContent-Type: " + type + "\r\nContent-Length: " + std::to_string(length)
                         + "\r\nX-Content-Type-Options: nosniff\r\nConnection: close\r\n" + extra + "\r\n";
        return sendAll(fd, text.data(), text.size());
    }
    void page(int fd, bool body, const std::string& status, const std::string& html, const std::string& extra = "") {
        if (head(fd, status, "text/html; charset=utf-8", html.size(), extra) && body) sendAll(fd, html.data(), html.size());
    }

    static std::string escape(const std::string& s, bool url) {
        std::string out;
        char hex[8];
        for (unsigned char c : s) {
            if (url ? !isalnum(c) && !strchr("-_.~", c) : strchr("&<>\"", c) != nullptr) {
                snprintf(hex, sizeof hex, url ? "%%%02X" : "&#%d;", c);
                out += hex;
            } else out += c;
        }
        return out;
    }

    static std::string listing(const std::string& virt, DIR* d, const std::string& dir) {
        std::vector<std::pair<std::string, std::string>> rows;  // sort key, html
        while (dirent* e = readdir(d)) {
            std::string name = e->d_name;
            struct stat st;
            if (name == "." || name == ".." || stat((dir + name).c_str(), &st)) continue;
            const char* slash = S_ISDIR(st.st_mode) ? "/" : "";
            // "./" keeps a name with a colon from being read as a web address.
            rows.push_back({(*slash ? "0" : "1") + name, "<tr><td><a href=\"./" + escape(name, true) + slash + "\">" + escape(name, false)
                            + slash + "</a><td>" + (*slash ? "" : formatSize(st.st_size)) + "\n"});
        }
        std::sort(rows.begin(), rows.end());
        std::string title = escape(virt, false), out = "<!DOCTYPE html><meta name=viewport content=\"width=device-width\"><title>Shelf: " + title
            + "</title><style>body{font:16px sans-serif;margin:2em}td{padding:.3em 2em .3em 0}</style><h1>" + title + "</h1>\n"
            + (virt == "/" ? "" : "<p><a href=\"../\">Up</a>\n") + "<table>\n";
        for (const auto& r : rows) out += r.second;
        return out + "</table>\n";
    }

    void file(int fd, bool body, const std::string& virt, long long size, const std::string& range) {
        FILE* f = fopen((root + virt).c_str(), "rb");
        if (!f) return page(fd, body, "403 Forbidden", "Cannot read that file.");
        long long from = 0, to = size - 1;
        std::string status = "200 OK", extra = "Accept-Ranges: bytes\r\n";
        if (range.rfind("bytes=", 0) == 0 && range.find(',') == std::string::npos) {
            const char* dash = strchr(range.c_str() + 6, '-');
            if (dash == range.c_str() + 6) from = std::max(0LL, size - atoll(dash + 1));  // the last n bytes
            else if (dash) {
                from = atoll(range.c_str() + 6);
                if (isdigit((unsigned char)dash[1])) to = std::min(to, atoll(dash + 1));
            }
            if (from < 0 || from > to) {
                fclose(f);
                return page(fd, body, "416 Range Not Satisfiable", "", "Content-Range: bytes */" + std::to_string(size) + "\r\n");
            }
            status = "206 Partial Content";
            extra += "Content-Range: bytes " + std::to_string(from) + "-" + std::to_string(to) + "/" + std::to_string(size) + "\r\n";
        }
        // Everything else is only offered as a download, so a page on the card cannot run in the browser.
        const char* type = hasExt(virt, ".jpg") ? "image/jpeg" : hasExt(virt, ".png") ? "image/png" : hasExt(virt, ".mp4") ? "video/mp4"
                         : hasExt(virt, ".txt") || hasExt(virt, ".log") || hasExt(virt, ".ini") ? "text/plain; charset=utf-8" : "application/octet-stream";
        if (!fseeko(f, from, SEEK_SET) && head(fd, status, type, to - from + 1, extra) && body) sendFile(fd, f, virt, to - from + 1);
        fclose(f);
    }

    void answer(int fd, const std::string& request) {
        size_t a = request.find(' '), b = request.find(' ', a + 1);
        if (request.find("\r\n\r\n") == std::string::npos || b == std::string::npos) return;
        std::string method = request.substr(0, a), target = request.substr(a + 1, b - a - 1), sent = header(request, "Authorization");
        target = target.substr(0, target.find('?'));
        bool body = method != "HEAD";
        if (body && method != "GET") return page(fd, true, "405 Method Not Allowed", "This server only sends files.", "Allow: GET, HEAD\r\n");
        if (sent != "Basic " + base64("shelf:" + password)) {
            if (!sent.empty()) { std::this_thread::sleep_for(std::chrono::seconds(1)); note("Wrong user name or password"); }
            return page(fd, body, "401 Unauthorized", "Sign in as shelf, with the password on the console.",
                        "WWW-Authenticate: Basic realm=\"Shelf\", charset=\"UTF-8\"\r\n");
        }
        std::string virt = resolve("/", urlDecode(target)), dir = root + (virt == "/" ? "/" : virt + "/");
        struct stat st;
        if (stat((virt == "/" ? dir : root + virt).c_str(), &st)) return page(fd, body, "404 Not Found", "Not found.");
        if (!S_ISDIR(st.st_mode)) return file(fd, body, virt, st.st_size, header(request, "Range"));
        if (target.back() != '/') {  // the links on the page need it
            std::string to = target.substr(target.rfind('/') + 1) + "/";
            return page(fd, body, "301 Moved Permanently", "", "Location: ./" + to + "\r\n");
        }
        DIR* d = opendir(dir.c_str());
        if (!d) return page(fd, body, "403 Forbidden", "Cannot list that folder.");
        page(fd, body, "200 OK", listing(virt, d, dir));
        closedir(d);
    }

    void serve(int fd, uint32_t) override {
        std::string request;
        char chunk[1024];
        ssize_t n;
        while (request.find("\r\n\r\n") == std::string::npos && request.size() < 8192 && wait(fd, POLLIN, 15)
               && (n = recv(fd, chunk, sizeof chunk, 0)) > 0) request.append(chunk, n);
        answer(fd, request);
        hangUp(fd);
        clients--;
    }

public:
    ~HttpServer() { stop(); }  // before serve() goes away
};
