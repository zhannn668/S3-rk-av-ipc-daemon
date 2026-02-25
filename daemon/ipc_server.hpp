#pragma once

#include "orchestrator.hpp"
#include <atomic>
#include <string>

class IpcServer {
public:
    static constexpr const char* SOCK_PATH = "/tmp/rkavd.sock";

    explicit IpcServer(Orchestrator& orch);
    ~IpcServer();

    // 阻塞运行，直到 requestStop() 被调用
    int run();

    // 线程安全：从信号处理器调用
    static void requestStop();

private:
    Orchestrator& orch_;
    int server_fd_ = -1;
    static std::atomic<bool> stop_flag_;

    std::string handleCommand(const std::string& cmd);
    void handleClient(int client_fd);
};
