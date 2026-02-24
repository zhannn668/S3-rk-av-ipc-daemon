#pragma once

#include "apps/app_config.h"
#include "lib/core/av_stats.h"
#include "lib/media/sync/avsync.h"
#include "include/rkav/bqueue.h"
#include <stdatomic.h>


#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ORCH_STATE_IDLE = 0,
    ORCH_STATE_RUNNING,
    ORCH_STATE_STOPPING,
} OrchState;

typedef struct {
    OrchState state;

    AppConfig cfg;
    AvStats   stats;
    AvSync    avsync;

    /* 队列 */
    BQueue raw_vq;
    BQueue h264_q;
    BQueue aud_q;

    /* pipeline 线程句柄 */
    pthread_t th_vcap, th_venc, th_acap;
    pthread_t th_h264sink, th_pcmsink;
    pthread_t th_stat;

    /* 用于通知 pipeline 线程停止 */
    atomic_int pipeline_stop;

    /* pts delta（沿用 S2 的原子变量） */
    atomic_uint_fast64_t video_pts_delta_us;
    atomic_uint_fast64_t audio_pts_delta_us;

    pthread_mutex_t mu;  /* 保护 state 和所有 start/stop 操作 */
} Orchestrator;

int  orch_init(Orchestrator *o, int argc, char **argv);
void orch_destroy(Orchestrator *o);

/* 以下三个函数必须在同一线程（IPC server 线程）串行调用 */
int  orch_start(Orchestrator *o, char *resp, size_t resp_size);
int  orch_stop(Orchestrator *o, char *resp, size_t resp_size);
int  orch_status(Orchestrator *o, char *resp, size_t resp_size);

#ifdef __cplusplus
}
#endif

