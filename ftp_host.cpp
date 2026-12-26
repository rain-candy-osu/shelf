// PC test server: ftp_host <folder>
#include "ftp.hpp"
int main(int, char** argv) {
    FtpServer s;
    if (!s.start(5599, argv[1], "pw")) return 1;
    std::this_thread::sleep_for(std::chrono::seconds(60));
}
