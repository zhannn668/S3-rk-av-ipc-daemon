#include "ipc_server.hpp"

extern "C" {
#include "lib/utils/log.h"
}

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <cstring>
#include <cerrno>
#include <algorithm>

std::atomic<bool> IpcServer::stop_flag_{false};

IpcServer::IpcServer(Orchestrator& orch) : orch_(orch) {}

IpcServer::~IpcServer() {
    if (server_fd_ >= 0) {
        close(server_fd_);
        unlink(SOCK_PATH);
    }
}

void IpcServer::requestStop() {
    stop_flag_.store(true, std::memory_order_release);
}

std::string IpcServer::handleCommand(const std::string& cmd) {
    // 转小写比较
    std::string lower = cmd;
    std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);

    if (lower == "start")  return orch_.start();
    if (lower == "stop")   return orch_.stop();
    if (lower == "status") return orch_.status();
    
    return R"(ERR {"msg":"unknown cmd: )" + cmd + R"("})";
}

void IpcServer::handleClient(int client_fd) {
    char buf[256] = {};
    ssize_t n = read(client_fd, buf, sizeof(buf) - 1);
    if (n <= 0) return;

    // 去掉尾部换行
    while (n > 0 && (buf[n-1] == '\n' || buf[n-1] == '\r')) {
        buf[--n] = '\0';
    }

    LOGI("[ipc] recv cmd: \"%s\"", buf);
    
    std::string resp = handleCommand(std::string(buf, n));
    resp += "\n";
    write(client_fd, resp.c_str(), resp.size());
}

int IpcServer::run() {
    stop_flag_.store(false);
    unlink(SOCK_PATH);

    server_fd_ = socket(AF_UNIX, SOCK_STREAM, 0);
    if (server_fd_ < 0) {
        LOGE("[ipc] socket() failed: %s", strerror(errno));
        return -1;
    }

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, SOCK_PATH, sizeof(addr.sun_path) - 1);

    if (bind(server_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        LOGE("[ipc] bind() failed: %s", strerror(errno));
        return -1;
    }

    if (listen(server_fd_, 5) < 0) {
        LOGE("[ipc] listen() failed: %s", strerror(errno));
        return -1;
    }

    LOGI("[ipc] listening on %s", SOCK_PATH);

    // accept 超时 1s，用于检查退出标志
    timeval tv{1, 0};
    setsockopt(server_fd_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    while (!stop_flag_.load(std::memory_order_acquire)) {
        int client_fd = accept(server_fd_, nullptr, nullptr);
        if (client_fd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) continue;
            if (stop_flag_.load()) break;
            LOGW("[ipc] accept() error: %s", strerror(errno));
            continue;
        }
        handleClient(client_fd);
        close(client_fd);
    }

    close(server_fd_);
    server_fd_ = -1;
    unlink(SOCK_PATH);
    return 0;
}
