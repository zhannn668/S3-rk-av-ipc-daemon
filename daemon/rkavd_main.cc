#include "orchestrator.hpp"
#include "ipc_server.hpp"

#include <signal.h>

extern "C" {
#include "lib/utils/log.h"
}

static void signal_handler(int sig) {
    (void)sig;
    LOGW("[rkavd] caught signal %d, shutting down...", sig);
    IpcServer::requestStop();
}

int main(int argc, char** argv) {
    // 注册信号处理
    struct sigaction sa{};
    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT,  &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);

    LOGI("========================================");
    LOGI("  rkavd starting...");
    LOGI("========================================");

    Orchestrator orch;
    if (orch.init(argc, argv) != 0) {
        LOGE("[rkavd] orchestrator init failed");
        return -1;
    }

    LOGI("[rkavd] state=IDLE, waiting for commands on %s", IpcServer::SOCK_PATH);

    IpcServer server(orch);
    server.run();

    // RAII：Orchestrator 析构时自动 stop pipeline
    LOGI("[rkavd] exited cleanly");
    return 0;
}
