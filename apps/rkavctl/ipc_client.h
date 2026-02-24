#pragma once

#ifdef __cplusplus
extern "C" {
#endif
#include <stddef.h>
#define RKAVD_SOCK_PATH "/tmp/rkavd.sock"

/*
 * 向 rkavd 发送命令并接收响应
 * @param cmd    "START" / "STOP" / "STATUS"
 * @param resp   输出缓冲区
 * @param resp_sz 缓冲区大小
 * @return 0=成功, -1=连接失败
 */
int rkavctl_send(const char *cmd, char *resp, size_t resp_sz);

#ifdef __cplusplus
}
#endif