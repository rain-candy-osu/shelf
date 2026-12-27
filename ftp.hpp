#pragma once
// Small FTP server: passive mode, local network only. Plain sockets, so it can be tested on a PC.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <memory>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "copy.hpp"
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

class FtpServer {
protected:  // http.hpp builds on this
    std::string root, password;  // root has no trailing '/'
    int listener = -1;
    std::atomic<bool> stopping{false};
    std::atomic<int> clients{0};
    std::thread acceptor;
    std::mutex lock;
    std::deque<std::string> lines;
    // Transfers running at the same time share one progress count.
    std::atomic<long long> moved{0};
    long long expected = 0;
    int running = 0;
    bool sizeUnknown = false;
    std::chrono::steady_clock::time_point began;

    void begin(long long size) {  // -1: not known
        std::lock_guard<std::mutex> g(lock);
        if (!running++) moved = 0, expected = 0, sizeUnknown = false, began = std::chrono::steady_clock::now();
        if (size < 0) sizeUnknown = true;
        else expected += size;
    }
    void end() {
        std::lock_guard<std::mutex> g(lock);
        running--;
    }

    void note(const std::string& s) {
        std::lock_guard<std::mutex> g(lock);
        lines.push_back(s);
        if (!logFile.empty()) {
            if (FILE* f = fopen(logFile.c_str(), "a")) { fprintf(f, "%s\n", s.c_str()); fclose(f); }
        }
        if (lines.size() > 28) lines.pop_front();
    }

    // Waits for the socket, giving up on stop or after `seconds`.
    bool wait(int fd, short events, int seconds) {
        for (int i = 0; i < seconds * 5 && !stopping; i++) {
            pollfd p = {fd, events, 0};
            int n = poll(&p, 1, 200);
            if (n > 0) return true;
            if (n < 0 && errno != EINTR) { note("poll failed: " + std::string(strerror(errno))); return false; }
        }
        return false;
    }
    bool sendAll(int fd, const char* data, size_t len) {
        while (len) {
            if (!wait(fd, POLLOUT, 60)) { note("Send stalled or server stopping"); return false; }
            ssize_t n = send(fd, data, len < CHUNK ? len : CHUNK, MSG_NOSIGNAL);
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue;
            if (n <= 0) { note("send failed: " + std::string(strerror(errno))); return false; }
            data += n;
            len -= n;
        }
        return true;
    }
    // Closing with unread input can reset the connection, so say goodbye and drain first.
    static void hangUp(int fd) {
        shutdown(fd, SHUT_WR);
        char junk[256];
        pollfd p = {fd, POLLIN, 0};
        for (int i = 0; i < 10 && poll(&p, 1, 100) > 0 && recv(fd, junk, sizeof junk, 0) > 0; i++) {}
        close(fd);
    }

    static bool isLocal(uint32_t a) {  // host byte order
        return (a >> 24) == 10 || (a >> 24) == 127 || (a >> 20) == 0xAC1 || (a >> 16) == 0xC0A8 || (a >> 16) == 0xA9FE;
    }

    // Resolves a client path against cwd. The result starts with '/' and can never climb above the root.
    static std::string resolve(const std::string& cwd, const std::string& arg) {
        std::string in = !arg.empty() && arg[0] == '/' ? arg : cwd + "/" + arg;
        std::vector<std::string> parts;
        for (size_t at = 0; at <= in.size();) {
            size_t end = in.find('/', at);
            if (end == std::string::npos) end = in.size();
            std::string p = in.substr(at, end - at);
            if (p == "..") { if (!parts.empty()) parts.pop_back(); }
            else if (!p.empty() && p != ".") parts.push_back(p);
            at = end + 1;
        }
        std::string out;
        for (const auto& p : parts) out += "/" + p;
        return out.empty() ? "/" : out;
    }

    static std::string facts(const struct stat& st, const std::string& name, const char* style) {
        char when[32], line[96];
        tm t = *gmtime(&st.st_mtime);
        bool dir = S_ISDIR(st.st_mode);
        if (!strcmp(style, "LIST")) {
            strftime(when, sizeof when, "%b %d  %Y", &t);
            snprintf(line, sizeof line, "%s 1 shelf shelf %12lld %s ", dir ? "drwxr-xr-x" : "-rw-r--r--", (long long)st.st_size, when);
        } else {
            strftime(when, sizeof when, "%Y%m%d%H%M%S", &t);
            snprintf(line, sizeof line, "type=%s;size=%lld;modify=%s; ", dir ? "dir" : "file", (long long)st.st_size, when);
        }
        return line + name + "\r\n";
    }

    struct Session {
        int ctrl, pasv = -1, failures = 0;
        uint32_t peer;
        bool user = false, in = false;
        std::string cwd = "/", from, buffer;
        long long rest = 0, announced = -1;  // announced: upload size from ALLO
    };

    bool reply(Session& s, const std::string& text) {
        std::string line = text + "\r\n";
        return sendAll(s.ctrl, line.data(), line.size());
    }

    void openPassive(Session& s, bool extended) {
        if (s.pasv >= 0) close(s.pasv);
        s.pasv = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a = {}, me = {};
        socklen_t len = sizeof me;
        getsockname(s.ctrl, (sockaddr*)&me, &len);
        a.sin_family = AF_INET;
        a.sin_addr = me.sin_addr;
        len = sizeof a;
        if (s.pasv < 0 || bind(s.pasv, (sockaddr*)&a, sizeof a) || listen(s.pasv, 1) || getsockname(s.pasv, (sockaddr*)&a, &len)) {
            reply(s, "425 Cannot open a data port");
            return;
        }
        unsigned port = ntohs(a.sin_port), ip = ntohl(me.sin_addr.s_addr);
        char text[96];
        if (extended) snprintf(text, sizeof text, "229 Entering passive mode (|||%u|)", port);
        else snprintf(text, sizeof text, "227 Entering passive mode (%u,%u,%u,%u,%u,%u)",
                      ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255, port >> 8, port & 255);
        reply(s, text);
    }

    // Accepts the data connection, only from the same computer as the control connection.
    int openData(Session& s) {
        int fd = -1;
        if (s.pasv >= 0 && reply(s, "150 Opening data connection") && wait(s.pasv, POLLIN, 30)) {
            sockaddr_in a = {};
            socklen_t len = sizeof a;
            fd = accept(s.pasv, (sockaddr*)&a, &len);
            if (fd >= 0 && ntohl(a.sin_addr.s_addr) != s.peer) { close(fd); fd = -1; }
        }
        if (s.pasv >= 0) close(s.pasv);
        s.pasv = -1;
        if (fd < 0) reply(s, "425 Use passive mode");
        return fd;
    }

    void list(Session& s, const std::string& cmd, std::string arg) {
        if (cmd != "MLSD" && !arg.empty() && arg[0] == '-') arg.clear();  // clients send "LIST -a"
        std::string dir = root + resolve(s.cwd, arg) + "/";
        DIR* d = opendir(dir.c_str());
        if (!d) { reply(s, "550 Cannot list that folder"); return; }
        int fd = openData(s);
        if (fd >= 0) {
            bool ok = true;
            while (ok) {
                dirent* e = readdir(d);
                if (!e) break;
                std::string name = e->d_name;
                struct stat st;
                if (name == "." || name == ".." || stat((dir + name).c_str(), &st)) continue;
                std::string line = cmd == "NLST" ? name + "\r\n" : facts(st, name, cmd == "LIST" ? "LIST" : "MLSD");
                ok = sendAll(fd, line.data(), line.size());
            }
            hangUp(fd);
            reply(s, ok ? "226 Done" : "426 Transfer stopped");
        }
        closedir(d);
    }

    // Sends the rest of f, or only `length` bytes when it is not -1.
    bool sendFile(int fd, FILE* f, const std::string& virt, long long length) {
        note("Sending " + virt);
        begin(length);
        std::vector<char> buf(CHUNK);
        bool ok = true;
        size_t n;
        for (unsigned long long left = length; ok && left && (n = fread(buf.data(), 1, std::min<unsigned long long>(buf.size(), left), f)) > 0; left -= n)
            if ((ok = sendAll(fd, buf.data(), n))) moved += n;
        if (ferror(f)) { ok = false; note("Reading the SD card failed"); }
        end();
        note((ok ? "Sent " : "Stopped sending ") + virt);
        return ok;
    }

    void download(Session& s, const std::string& virt) {
        FILE* f = fopen((root + virt).c_str(), "rb");
        if (!f || fseeko(f, s.rest, SEEK_SET)) { if (f) fclose(f); reply(s, "550 Cannot read that file"); return; }
        int fd = openData(s);
        if (fd >= 0) {
            struct stat st;
            bool ok = sendFile(fd, f, virt, !stat((root + virt).c_str(), &st) ? std::max(0LL, (long long)st.st_size - s.rest) : -1);
            hangUp(fd);
            reply(s, ok ? "226 Done" : "426 Transfer stopped");
        }
        fclose(f);
    }

    // A new upload goes to "<name>.partial" first, so a broken one never replaces a good file.
    // Resumed and appended uploads write to the file itself.
    void upload(Session& s, const std::string& virt, bool append) {
        std::string path = root + virt, target = append || s.rest ? path : path + ".partial";
        struct stat old;
        // Continuing now would add the new file's end to the old file.
        if (target == path && !stat((path + ".partial").c_str(), &old)) {
            reply(s, "550 An earlier upload broke off. Send the whole file again.");
            return;
        }
        uint64_t at = !append ? s.rest : !stat(path.c_str(), &old) ? old.st_size : 0;
        FILE* f = fopen(target.c_str(), append ? "ab" : s.rest ? "r+b" : "wb");
        if (!f || (s.rest && fseeko(f, s.rest, SEEK_SET))) { if (f) fclose(f); reply(s, "550 Cannot write that file"); return; }
        int fd = openData(s);
        bool ok = fd >= 0, full = false;
        if (ok) {
            note("Receiving " + virt);
            begin(s.announced);
            std::vector<char> buf(CHUNK);
            ssize_t n = -1;
            while (wait(fd, POLLIN, 60) && (n = recv(fd, buf.data(), buf.size(), 0)) > 0)
                if (!bigWrite(f, target, at, buf.data(), n)) { full = true; break; }
                else moved += n;
            ok = n == 0;
            if (n < 0 && !full) note("Receive failed: " + std::string(strerror(errno)));
            close(fd);
            end();
        }
        if (!f || fclose(f)) { ok = false; full = true; }
        if (ok && target != path) {
            struct stat st;
            if (!stat(path.c_str(), &st)) unlink(path.c_str());
            ok = !rename(target.c_str(), path.c_str());
        }
        if (fd < 0) { if (target != path) unlink(target.c_str()); return; }
        reply(s, ok ? "226 Done" : full ? "552 Write failed, is the card full?" : "426 Transfer stopped");
        note((ok ? "Received " : "Incomplete: ") + virt);
    }

    // Returns false to end the session.
    bool handle(Session& s, const std::string& cmd, const std::string& arg) {
        if (cmd == "QUIT") { reply(s, "221 Bye"); return false; }
        if (cmd == "USER") { s.user = arg == "shelf"; s.in = false; return reply(s, "331 Password please"); }
        if (cmd == "PASS") {
            if (s.user && arg == password) { s.in = true; note("Computer signed in"); return reply(s, "230 Signed in"); }
            std::this_thread::sleep_for(std::chrono::seconds(1));
            note("Wrong user name or password");
            reply(s, "530 Sign in failed");
            return ++s.failures < 3;
        }
        if (cmd == "FEAT") return reply(s, "211-Features\r\n UTF8\r\n EPSV\r\n SIZE\r\n MDTM\r\n REST STREAM\r\n MLST type*;size*;modify*;\r\n211 End");
        if (cmd == "SYST") return reply(s, "215 UNIX Type: L8");
        if (!s.in) return reply(s, "530 Sign in first");

        std::string virt = resolve(s.cwd, arg), path = root + virt;
        struct stat st;
        bool exists = !stat((virt == "/" ? root + "/" : path).c_str(), &st);
        bool change = virt != "/";  // the root itself cannot be removed or renamed

        if (cmd == "NOOP" || cmd == "OPTS" || cmd == "TYPE") return reply(s, "200 OK");
        if (cmd == "PWD" || cmd == "XPWD") return reply(s, "257 \"" + s.cwd + "\"");
        if (cmd == "CWD" || cmd == "CDUP") {
            if (cmd == "CDUP") { s.cwd = resolve(s.cwd, ".."); return reply(s, "250 OK"); }
            if (!exists || !S_ISDIR(st.st_mode)) return reply(s, "550 No such folder");
            s.cwd = virt;
            return reply(s, "250 OK");
        }
        if (cmd == "PASV" || cmd == "EPSV") openPassive(s, cmd == "EPSV");
        else if (cmd == "LIST" || cmd == "NLST" || cmd == "MLSD") list(s, cmd, arg);
        else if (cmd == "MLST") {
            if (!exists) return reply(s, "550 Not found");
            std::string f = facts(st, virt, "MLSD");
            return reply(s, "250-Info\r\n " + f + "250 End");
        }
        else if (cmd == "SIZE" || cmd == "MDTM") {
            if (!exists || S_ISDIR(st.st_mode)) return reply(s, "550 Not a file");
            char text[32];
            if (cmd == "SIZE") snprintf(text, sizeof text, "%lld", (long long)st.st_size);
            else strftime(text, sizeof text, "%Y%m%d%H%M%S", gmtime(&st.st_mtime));
            return reply(s, std::string("213 ") + text);
        }
        else if (cmd == "ALLO") { s.announced = std::max(-1LL, atoll(arg.c_str())); return reply(s, "200 OK"); }
        else if (cmd == "REST") { s.rest = atoll(arg.c_str()); if (s.rest < 0) s.rest = 0; return reply(s, "350 OK"); }
        else if (cmd == "RETR") { download(s, virt); s.rest = 0; }
        else if (cmd == "STOR" || cmd == "APPE") { upload(s, virt, cmd == "APPE"); s.rest = 0; s.announced = -1; }
        else if (cmd == "DELE") { bool ok = change && !unlink(path.c_str()); if (ok) note("Deleted " + virt); return reply(s, ok ? "250 Deleted" : "550 Cannot delete"); }
        else if (cmd == "RMD") { bool ok = change && !rmdir(path.c_str()); if (ok) note("Deleted " + virt); return reply(s, ok ? "250 Deleted" : "550 Folder not empty?"); }
        else if (cmd == "MKD") return reply(s, !mkdir(path.c_str(), 0777) ? "257 \"" + virt + "\" created" : "550 Cannot create");
        else if (cmd == "RNFR") { if (!exists || !change) return reply(s, "550 Not found"); s.from = path; return reply(s, "350 Ready"); }
        else if (cmd == "RNTO") {
            bool ok = change && !s.from.empty() && !exists && !rename(s.from.c_str(), path.c_str());
            s.from.clear();
            return reply(s, ok ? "250 Renamed" : "553 Cannot rename, is the name taken?");
        }
        else return reply(s, "502 Not supported");
        return true;
    }

    virtual void serve(int fd, uint32_t peer) {
        Session s;
        s.ctrl = fd;
        s.peer = peer;
        reply(s, "220 Shelf FTP");
        char chunk[512];
        while (wait(s.ctrl, POLLIN, 300)) {
            ssize_t n = recv(s.ctrl, chunk, sizeof chunk, 0);
            if (n <= 0) break;
            s.buffer.append(chunk, n);
            size_t end;
            bool open = true;
            while (open && (end = s.buffer.find('\n')) != std::string::npos) {
                std::string line = s.buffer.substr(0, end);
                s.buffer.erase(0, end + 1);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                size_t space = line.find(' ');
                std::string cmd = line.substr(0, space);
                for (char& c : cmd) c = toupper((unsigned char)c);
                open = handle(s, cmd, space == std::string::npos ? "" : line.substr(space + 1));
            }
            if (!open || s.buffer.size() > 4096) break;
        }
        if (s.pasv >= 0) close(s.pasv);
        hangUp(s.ctrl);
        clients--;
    }

    void run() {
        struct Worker { std::thread thread; std::shared_ptr<std::atomic<bool>> done; };
        std::vector<Worker> workers;
        while (!stopping) {
            // Free the threads of finished connections.
            for (size_t i = workers.size(); i-- > 0;)
                if (*workers[i].done) { workers[i].thread.join(); workers.erase(workers.begin() + i); }
            if (!wait(listener, POLLIN, 1)) continue;
            sockaddr_in a = {};
            socklen_t len = sizeof a;
            int fd = accept(listener, (sockaddr*)&a, &len);
            if (fd < 0) { note("accept failed: " + std::string(strerror(errno))); continue; }
            uint32_t peer = ntohl(a.sin_addr.s_addr);
            if (!isLocal(peer)) { close(fd); continue; }
            if (clients >= MAX_CLIENTS) {
                note("Refused: too many connections");
                const char busy[] = "421 Too many connections\r\n";
                sendAll(fd, busy, sizeof busy - 1);
                hangUp(fd);
                continue;
            }
            clients++;
            auto done = std::make_shared<std::atomic<bool>>(false);
            workers.push_back({std::thread([this, fd, peer, done] { serve(fd, peer); *done = true; }), done});
        }
        for (auto& w : workers) w.thread.join();
    }

public:
    static const int MAX_CLIENTS = 8;
    static const size_t CHUNK = 64 * 1024;
    std::string logFile;  // set before start() to also keep the log in a file

    bool start(uint16_t port, const std::string& folder, const std::string& secret) {
        root = folder;
        password = secret;
        listener = socket(AF_INET, SOCK_STREAM, 0);
        int on = 1;
        setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
        sockaddr_in a = {};
        a.sin_family = AF_INET;
        a.sin_port = htons(port);
        if (listener < 0 || bind(listener, (sockaddr*)&a, sizeof a) || listen(listener, 4)) return false;
        stopping = false;
        acceptor = std::thread(&FtpServer::run, this);
        return true;
    }
    void stop() {
        stopping = true;
        if (acceptor.joinable()) acceptor.join();
        if (listener >= 0) close(listener);
        listener = -1;
    }
    virtual ~FtpServer() { stop(); }
    struct Progress { long long done, total; bool running; double seconds; };  // total 0: not known
    Progress progress() {
        std::lock_guard<std::mutex> g(lock);
        std::chrono::duration<double> took = std::chrono::steady_clock::now() - began;
        return {moved, sizeUnknown ? 0 : expected, running > 0, took.count()};
    }
    std::deque<std::string> log() {
        std::lock_guard<std::mutex> g(lock);
        return lines;
    }
};
