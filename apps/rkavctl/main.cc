#include <iostream>
#include <string>
#include <cstring>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

extern "C" {
#include "lib/utils/log.h"
}

static constexpr const char* SOCK_PATH = "/tmp/rkavd.sock";

static std::string send_command(const std::string& cmd) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return "ERROR: socket() failed";

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, SOCK_PATH, sizeof(addr.sun_path) - 1);

    if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        close(fd);
        return "Failed to connect to rkavd. Is it running?";
    }

    write(fd, cmd.c_str(), cmd.size());

    char buf[1024] = {};
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);

    return (n > 0) ? std::string(buf, n) : "ERROR: no response";
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: rkavctl <start|stop|status>\n";
        return 1;
    }

    std::string resp = send_command(argv[1]);
    std::cout << resp << std::endl;
    return 0;
}