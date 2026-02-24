#include "orchestrator.h"
#include "ipc_server.h"
#include "lib/utils/log.h"

#include <stdio.h>
#include <signal.h>
#include <pthread.h>

static void signal_handler(int sig)
{
    (void)sig;
    LOGW("[rkavd] caught signal %d, shutting down...", sig);
    ipc_server_request_stop();
}

int main(int argc, char **argv)
{
    /* 注册信号处理 */
    struct sigaction sa;
    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT,  &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    LOGI("========================================");
    LOGI("  rkavd (S3) starting...");
    LOGI("========================================");

    Orchestrator orch;
    if (orch_init(&orch, argc, argv) != 0) {
        LOGE("[rkavd] orchestrator init failed");
        return -1;
    }

    LOGI("[rkavd] state=IDLE, waiting for commands on %s", RKAVD_SOCK_PATH);

    /* 阻塞在 IPC server 循环，直到收到 SIGINT/SIGTERM */
    ipc_server_run(&orch);

    /* 优雅关闭：如果 pipeline 还在跑，停掉它 */
    orch_destroy(&orch);

    LOGI("[rkavd] exited cleanly");
    return 0;
}
