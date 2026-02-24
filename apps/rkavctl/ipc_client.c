#include "ipc_client.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
int rkavctl_send(const char *cmd, char *resp, size_t resp_sz)
{
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("socket");
        return -1;
    }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, RKAVD_SOCK_PATH, sizeof(addr.sun_path) - 1);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("connect (is rkavd running?)");
        close(fd);
        return -1;
    }

    /* 发送命令 + '\n' */
    char buf[256];
    int n = snprintf(buf, sizeof(buf), "%s\n", cmd);
    write(fd, buf, (size_t)n);

    /* 接收响应 */
    ssize_t r = read(fd, resp, resp_sz - 1);
    if (r > 0) {
        resp[r] = '\0';
    } else {
        snprintf(resp, resp_sz, "(no response)\n");
    }

    close(fd);
    return 0;
}