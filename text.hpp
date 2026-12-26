#pragma once
// The parts of the text and hex viewers that can be tested on a PC.
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

// Lines keep their '\r', so saving an unchanged file gives the same bytes.
inline std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> out;
    size_t at = 0;
    for (size_t nl; (nl = text.find('\n', at)) != std::string::npos; at = nl + 1) out.push_back(text.substr(at, nl - at));
    out.push_back(text.substr(at));
    return out;
}

inline std::string joinLines(const std::vector<std::string>& lines) {
    std::string out;
    for (size_t i = 0; i < lines.size(); i++) out += (i ? "\n" : "") + lines[i];
    return out;
}

// The console only draws ASCII, and control bytes would move the cursor.
inline std::string printable(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (c == '\t') out += "    ";
        else if (c == '\r' || (c & 0xC0) == 0x80) continue;  // UTF-8 continuation: one '?' per character
        else out += c >= 32 && c < 127 ? (char)c : '?';
    }
    return out;
}

inline std::string hexRow(uint64_t offset, const uint8_t* data, size_t n) {
    char part[16];
    snprintf(part, sizeof part, "%08llX ", (unsigned long long)offset);
    std::string out = part, ascii;
    for (size_t i = 0; i < 16; i++) {
        if (i < n) snprintf(part, sizeof part, "%02X", data[i]);
        out += (i % 4 ? "" : " ") + std::string(i < n ? part : "  ") + (i % 4 < 3 ? " " : "");
        if (i < n) ascii += data[i] >= 32 && data[i] < 127 ? (char)data[i] : '.';
    }
    return out + " " + ascii;
}

// "0A ff 10" to bytes. False on anything that is not whole hex bytes.
inline bool parseHex(const std::string& s, std::vector<uint8_t>& out) {
    out.clear();
    int high = -1;
    for (char c : s) {
        if (c == ' ') { if (high >= 0) return false; continue; }
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (v < 0) return false;
        if (high < 0) high = v;
        else out.push_back(high * 16 + v), high = -1;
    }
    return high < 0 && !out.empty();
}
