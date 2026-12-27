// PC test server: ftp_host <folder> [http]
// A line on stdin asks for the progress count. Closing stdin stops the server.
#include <iostream>
#include <memory>
#include "http.hpp"
int main(int argc, char** argv) {
    std::unique_ptr<FtpServer> server(argc > 2 ? new HttpServer : new FtpServer);
    FtpServer& s = *server;
    if (!s.start(5599, argv[1], "pw")) return 1;
    for (std::string line; std::getline(std::cin, line);) {
        FtpServer::Progress p = s.progress();
        std::cout << p.done << " " << p.total << " " << p.running << std::endl;
    }
}
