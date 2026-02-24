#include "ipc_server.h"
#include "lib/utils/log.h"
#include "orchestrator.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <stdatomic.h>
#include <sys/socket.h>
#include <sys/un.h>

static atomic_int g_ipc_stop = 0;

void ipc_server_request_stop(void)
{
    atomic_store(&g_ipc_stop, 1);
}

static int handle_client(int client_fd, Orchestrator *o)
{
    char buf[256] = {0};
    ssize_t n = read(client_fd, buf, sizeof(buf) - 1);
    if (n <= 0) return -1;

    /* 去掉尾部换行 */
    while (n > 0 && (buf[n-1] == '\n' || buf[n-1] == '\r')) {
        buf[--n] = '\0';
    }

    LOGI("[ipc] recv cmd: \"%s\"", buf);

    char resp[1024] = {0};

    if (strcasecmp(buf, "START") == 0) {
        orch_start(o, resp, sizeof(resp));
    } else if (strcasecmp(buf, "STOP") == 0) {
        orch_stop(o, resp, sizeof(resp));
    } else if (strcasecmp(buf, "STATUS") == 0) {
        orch_status(o, resp, sizeof(resp));
    } else {
        snprintf(resp, sizeof(resp), "ERR {\"msg\":\"unknown cmd: %s\"}\n", buf);
    }

    write(client_fd, resp, strlen(resp));
    return 0;
}

int ipc_server_run(Orchestrator *o)
{
    atomic_store(&g_ipc_stop, 0);

    /* 清理旧的 socket 文件 */
    unlink(RKAVD_SOCK_PATH);

    int server_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (server_fd < 0) {
        LOGE("[ipc] socket() failed: %s", strerror(errno));
        return -1;
    }
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, RKAVD_SOCK_PATH, sizeof(addr.sun_path) - 1);

    if (bind(server_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        LOGE("[ipc] bind() failed: %s", strerror(errno));
        close(server_fd);
        return -1;
    }

    if (listen(server_fd, 5) < 0) {
        LOGE("[ipc] listen() failed: %s", strerror(errno));
        close(server_fd);
        return -1;
    }

    LOGI("[ipc] listening on %s", RKAVD_SOCK_PATH);

    /* 设置 accept 超时，以便定期检查 g_ipc_stop */
    struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };
    setsockopt(server_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    while (!atomic_load(&g_ipc_stop)) {
        int client_fd = accept(server_fd, NULL, NULL);
        if (client_fd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) continue; /* timeout */
            if (atomic_load(&g_ipc_stop)) break;
            LOGW("[ipc] accept() error: %s", strerror(errno));
            continue;
        }

        handle_client(client_fd, o);
        close(client_fd);
    }

    close(server_fd);
    unlink(RKAVD_SOCK_PATH);
    LOGI("[ipc] server stopped");
    return 0;
}

