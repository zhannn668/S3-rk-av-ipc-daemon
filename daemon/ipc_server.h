#pragma once

#include "orchestrator.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RKAVD_SOCK_PATH "/tmp/rkavd.sock"

/*
 * 阻塞运行 IPC 服务器，直到收到 SIGINT/SIGTERM
 * 内部：accept → read cmd → 调 orch_xxx → write resp → close client
 */
int ipc_server_run(Orchestrator *o);

/* 通知 server 退出（在 signal handler 中调用） */
void ipc_server_request_stop(void);

#ifdef __cplusplus
}
#endif