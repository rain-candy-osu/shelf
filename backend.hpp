#pragma once
// The protocol Librarian (librarian/) serves over USB, spoken from the console. Testable on a PC.
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

struct Backend {
    // Move exactly n bytes. False on a lost connection.
    std::function<bool(const void*, size_t)> send;
    std::function<bool(void*, size_t)> receive;

    enum { EXIT = 0, FILE_RANGE = 2, LIST = 3, REPORT = 4 };
    enum { REQUEST = 0, RESPONSE = 1, ACK = 2 };
    struct Header { char magic[4]; uint32_t type, command, size; };

    bool sendHeader(uint32_t type, uint32_t command, uint32_t size) {
        Header h = {{'D', 'B', 'I', '0'}, type, command, size};
        return send(&h, sizeof h);
    }
    bool expect(uint32_t type, uint32_t command, uint32_t* size = nullptr) {
        Header h;
        if (!receive(&h, sizeof h) || memcmp(h.magic, "DBI0", 4) || h.type != type || h.command != command) return false;
        if (size) *size = h.size;
        return true;
    }

    bool list(std::vector<std::string>& names) {
        uint32_t size = 0;
        if (!sendHeader(REQUEST, LIST, 0) || !expect(RESPONSE, LIST, &size) || size > 0x100000) return false;
        names.clear();
        if (!size) return true;
        std::string text(size, 0);
        if (!sendHeader(ACK, LIST, size) || !receive(&text[0], size)) return false;
        for (size_t at = 0, end; at < text.size(); at = end + 1) {
            end = text.find('\n', at);
            if (end == std::string::npos) end = text.size();
            if (end > at) names.push_back(text.substr(at, end - at));
        }
        return true;
    }

    bool read(const std::string& name, uint64_t offset, void* out, uint32_t n) {
        std::string request(16, 0);
        uint32_t length = name.size();
        memcpy(&request[0], &n, 4);
        memcpy(&request[4], &offset, 8);
        memcpy(&request[12], &length, 4);
        request += name;
        uint32_t got = 0;
        return sendHeader(REQUEST, FILE_RANGE, request.size()) && expect(ACK, FILE_RANGE)
            && send(request.data(), request.size()) && expect(RESPONSE, FILE_RANGE, &got) && got == n
            && sendHeader(ACK, FILE_RANGE, n) && receive(out, n);
    }

    // What the computer shows: "sd free\nsystem free\npackage\nwhat happened".
    bool report(uint64_t sdFree, uint64_t systemFree, const std::string& name, const std::string& result) {
        std::string text = std::to_string(sdFree) + "\n" + std::to_string(systemFree) + "\n" + name + "\n" + result;
        return sendHeader(REQUEST, REPORT, text.size()) && expect(ACK, REPORT)
            && send(text.data(), text.size()) && expect(RESPONSE, REPORT);
    }

    void exit() {
        if (sendHeader(REQUEST, EXIT, 0)) expect(RESPONSE, EXIT);
    }
};
