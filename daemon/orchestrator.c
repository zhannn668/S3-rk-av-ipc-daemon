#include "orchestrator.h"
#include "pipeline.h"
#include "lib/utils/log.h"
#include <stdio.h>
#include <string.h>

int orch_init(Orchestrator *o, int argc, char **argv)
{
    if (!o) return -1;
    memset(o, 0, sizeof(*o));

    pthread_mutex_init(&o->mu, NULL);
    o->state = ORCH_STATE_IDLE;
    atomic_store(&o->pipeline_stop, 0);
    atomic_store(&o->video_pts_delta_us, 0);
    atomic_store(&o->audio_pts_delta_us, 0);

    /* 加载配置 */
    app_config_load_default(&o->cfg);
    if (argc > 1) {
        if (app_config_parse_args(&o->cfg, argc, argv) != 0) {
            app_config_print_usage(argv[0]);
            return -1;
        }
    }
    app_config_print_summary(&o->cfg);

    return 0;
}

void orch_destroy(Orchestrator *o)
{
    if (!o) return;
    if (o->state == ORCH_STATE_RUNNING) {
        char buf[512];
        orch_stop(o, buf, sizeof(buf));
    }
    pthread_mutex_destroy(&o->mu);
}

int orch_start(Orchestrator *o, char *resp, size_t resp_size)
{
    pthread_mutex_lock(&o->mu);

    if (o->state == ORCH_STATE_RUNNING) {
        snprintf(resp, resp_size, "ERR {\"msg\":\"already running\"}\n");
        pthread_mutex_unlock(&o->mu);
        return -1;
    }

    LOGI("[orch] starting pipeline...");

    /* 重置统计 */
    av_stats_init(&o->stats);
    avsync_init(&o->avsync, o->cfg.fps);
    atomic_store(&o->pipeline_stop, 0);
    atomic_store(&o->video_pts_delta_us, 0);
    atomic_store(&o->audio_pts_delta_us, 0);

    /* 初始化队列 */
    if (bq_init(&o->raw_vq, 8) != 0 ||
        bq_init(&o->h264_q, 64) != 0 ||
        bq_init(&o->aud_q, 256) != 0) {
        snprintf(resp, resp_size, "ERR {\"msg\":\"queue init failed\"}\n");
        pthread_mutex_unlock(&o->mu);
        return -1;
    }

    /* 启动 pipeline 线程 */
    if (pipeline_start(o) != 0) {
        snprintf(resp, resp_size, "ERR {\"msg\":\"pipeline start failed\"}\n");
        bq_destroy(&o->raw_vq);
        bq_destroy(&o->h264_q);
        bq_destroy(&o->aud_q);
        pthread_mutex_unlock(&o->mu);
        return -1;
    }

    o->state = ORCH_STATE_RUNNING;
    snprintf(resp, resp_size, "OK {\"state\":\"RUNNING\"}\n");

    LOGI("[orch] pipeline started");
    pthread_mutex_unlock(&o->mu);
    return 0;
}

int orch_stop(Orchestrator *o, char *resp, size_t resp_size)
{
    pthread_mutex_lock(&o->mu);

    if (o->state != ORCH_STATE_RUNNING) {
        snprintf(resp, resp_size, "ERR {\"msg\":\"not running\"}\n");
        pthread_mutex_unlock(&o->mu);
        return -1;
    }

    LOGI("[orch] stopping pipeline...");
    o->state = ORCH_STATE_STOPPING;

    /* 通知所有线程停止 */
    atomic_store(&o->pipeline_stop, 1);

    /* 关闭队列，唤醒阻塞的 pop/push */
    bq_close(&o->raw_vq);
    bq_close(&o->h264_q);
    bq_close(&o->aud_q);

    /* 等待所有 pipeline 线程退出 */
    pipeline_join(o);

    /* 销毁队列 */
    bq_destroy(&o->raw_vq);
    bq_destroy(&o->h264_q);
    bq_destroy(&o->aud_q);

    /* 清理 avsync */
    avsync_deinit(&o->avsync);

    o->state = ORCH_STATE_IDLE;
    snprintf(resp, resp_size, "OK {\"state\":\"IDLE\"}\n");

    LOGI("[orch] pipeline stopped, back to IDLE");
    pthread_mutex_unlock(&o->mu);
    return 0;
}

int orch_status(Orchestrator *o, char *resp, size_t resp_size)
{
    pthread_mutex_lock(&o->mu);

    if (o->state != ORCH_STATE_RUNNING) {
        snprintf(resp, resp_size, "OK {\"state\":\"IDLE\"}\n");
        pthread_mutex_unlock(&o->mu);
        return 0;
    }

    /* 读取统计快照（原子读，不 exchange，stats_thread 会周期 exchange） */
    uint64_t fps = atomic_load(&o->stats.video_frames);
    uint64_t enc_bytes = atomic_load(&o->stats.enc_bytes);
    uint64_t drops = atomic_load(&o->stats.drop_count);

    size_t vq = bq_size(&o->raw_vq);
    size_t hq = bq_size(&o->h264_q);
    size_t aq = bq_size(&o->aud_q);

    uint64_t vd = atomic_load(&o->video_pts_delta_us);
    uint64_t ad = atomic_load(&o->audio_pts_delta_us);

    /* av_offset 从 avsync 读 */
    double av_off_ms = 0.0;
    pthread_mutex_lock(&o->avsync.mu);
    if (o->avsync.offset_locked) {
        av_off_ms = (double)o->avsync.offset_us / 1000.0;
    }
    pthread_mutex_unlock(&o->avsync.mu);

    snprintf(resp, resp_size,
             "OK {\"state\":\"RUNNING\","
             "\"fps\":%llu,"
             "\"bitrate_kbps\":%llu,"
             "\"drops\":%llu,"
             "\"queue_depth\":{\"raw_v\":%zu,\"h264\":%zu,\"audio\":%zu},"
             "\"video_pts_delta_us\":%llu,"
             "\"audio_pts_delta_us\":%llu,"
             "\"av_offset_ms\":%.2f}\n",
             (unsigned long long)fps,
             (unsigned long long)(enc_bytes * 8 / 1000),
             (unsigned long long)drops,
             vq, hq, aq,
             (unsigned long long)vd,
             (unsigned long long)ad,
             av_off_ms);

    pthread_mutex_unlock(&o->mu);
    return 0;
}
