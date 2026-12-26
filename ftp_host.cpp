// PC test server: ftp_host <folder>
// A line on stdin asks for the progress count. Closing stdin stops the server.
#include <iostream>
#include "ftp.hpp"
int main(int, char** argv) {
    FtpServer s;
    if (!s.start(5599, argv[1], "pw")) return 1;
    for (std::string line; std::getline(std::cin, line);) {
        FtpServer::Progress p = s.progress();
        std::cout << p.done << " " << p.total << " " << p.running << std::endl;
    }
}
