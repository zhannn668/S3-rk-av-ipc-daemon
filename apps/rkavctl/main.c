/*
 * rkavctl — 命令行工具，控制 rkavd
 *
 * 用法:
 *   rkavctl start    开始采集/编码
 *   rkavctl stop     停止并释放设备
 *   rkavctl status   查看实时指标
 */

#include "ipc_client.h"
#include <stdio.h>
#include <string.h>


static void print_usage(const char *prog)
{
    fprintf(stderr,
        "Usage: %s <command>\n"
        "\n"
        "Commands:\n"
        "  start    Start capture & encoding pipeline\n"
        "  stop     Stop pipeline, release devices\n"
        "  status   Show realtime metrics\n",
        prog);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        print_usage(argv[0]);
        return 1;
    }

    const char *cmd = argv[1];

    /* 验证命令 */
    if (strcasecmp(cmd, "start") != 0 &&
        strcasecmp(cmd, "stop") != 0 &&
        strcasecmp(cmd, "status") != 0) {
        fprintf(stderr, "Unknown command: %s\n\n", cmd);
        print_usage(argv[0]);
        return 1;
    }

    char resp[2048] = {0};
    if (rkavctl_send(cmd, resp, sizeof(resp)) != 0) {
        fprintf(stderr, "Failed to connect to rkavd. Is it running?\n");
        return 1;
    }

    /* 直接输出原始响应 */
    printf("%s", resp);

    /* 根据 OK/ERR 设置退出码 */
    if (strncmp(resp, "OK", 2) == 0) {
        return 0;
    }
    return 1;
}
