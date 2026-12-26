#pragma once
// Tickets found in a package. Plain C++ so it can be tested on a PC.
#include <cstdint>
#include <map>
#include <string>
#include <vector>

using TicketFiles = std::map<std::string, std::vector<uint8_t>>;  // file name -> contents
constexpr size_t TICKET_FILE_MAX = 0x10000;  // real ones are under 2 KB

inline bool endsWith(const std::string& s, const std::string& end) {
    return s.size() > end.size() && !s.compare(s.size() - end.size(), end.size(), end);
}
inline bool isTicketFile(const std::string& n) { return endsWith(n, ".tik") || endsWith(n, ".cert"); }

// "<rights id>.tik" needs its certificate chain in "<rights id>.cert".
inline std::string certName(const std::string& tik) { return tik.substr(0, tik.size() - 4) + ".cert"; }

// Returns why the tickets cannot be imported, or "".
inline std::string checkTickets(const TicketFiles& files) {
    for (const auto& [name, data] : files) {
        if (!endsWith(name, ".tik")) continue;
        if (data.size() < 0x2C0) return "The ticket is damaged.";
        auto cert = files.find(certName(name));
        if (cert == files.end() || cert->second.empty()) return "The ticket's certificate is missing.";
    }
    return "";
}
