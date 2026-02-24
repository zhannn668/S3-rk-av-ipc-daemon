#include "pipeline.h"
#include "lib/utils/log.h"
#include "lib/media/video/v4l2_capture.h"
#include "lib/media/video/encoder_mpp.h"
#include "lib/media/audio/audio_capture.h"
#include "include/rkav/types.h"
#include "include/rkav/time.h"
#include "plugins/sink_file/sink.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ============ helper ============ */

static inline int pl_should_stop(Orchestrator *o)
{
    return atomic_load(&o->pipeline_stop);
}

static void free_video_frame(VideoFrame *vf)
{
    if (!vf) return;
    free(vf->data);
    free(vf);
}

static void free_encoded_packet(EncodedPacket *ep)
{
    if (!ep) return;
    free(ep->data);
    free(ep);
}

static void free_audio_chunk(AudioChunk *ac)
{
    if (!ac) return;
    free(ac->data);
    free(ac);
}

/* ============ thread functions ============ */

/*
 * 以下每个线程函数的 arg 都是 Orchestrator*
 * 对比 S2 的 ThreadArgs（只含 AppConfig*），S3 的 Orchestrator 包含了全部上下文
 */
static void *video_capture_thread(void *arg)
{
    Orchestrator *o = (Orchestrator *)arg;
    const AppConfig *cfg = &o->cfg;

    V4L2Capture cap;
    if (v4l2_capture_open(&cap, cfg->video_device, cfg->width, cfg->height) != 0) {
    LOGE("[video_cap] open failed");
    atomic_store(&o->pipeline_stop,1);
    return NULL;
    }
    if(v4l2_capture_start(&cap) != 0)
    {
        LOGE("[video_cap] start failed");
        v4l2_capture_close(&cap);
        atomic_store(&o->pipeline_stop, 1);
        return NULL;
    }
    uint64_t frame_id = 0;
    int has_seq = 0;
    uint32_t last_seq = 0;

    while (!pl_should_stop(o)) {
        int index = -1;
        void *data = NULL;
        size_t len = 0;

        int ret = v4l2_capture_dqbuf(&cap, &index, &data, &len);
        if (ret == 1) { usleep(1000); continue; }
        if (ret < 0) {
            LOGE("[video_cap] dqbuf error");
            atomic_store(&o->pipeline_stop, 1);
            break;
        }

    /* 分配 VideoFrame，拷贝数据，设置 pts_us / frame_id */
        uint64_t pts = rkav_now_monotonic_us();

        VideoFrame *vf = (VideoFrame *)calloc(1, sizeof(VideoFrame));
        if (!vf) {
            v4l2_capture_qbuf(&cap, index);
            av_stats_add_drop(&o->stats, 1);
            continue;
        }
        vf->data = (uint8_t *)malloc(len);
        if (!vf->data) {
            free(vf);
            v4l2_capture_qbuf(&cap, index);
            av_stats_add_drop(&o->stats, 1);
            continue;
        }

        memcpy(vf->data, data, len);
        vf->size = len;
        vf->w = cfg->width;
        vf->h = cfg->height;
        vf->stride = cfg->width;
        vf->pts_us = pts;
        vf->frame_id = frame_id++;

        v4l2_capture_qbuf(&cap, index);

        int pr = bq_push(&o->raw_vq, vf);
        if (pr != 0) {
            free_video_frame(vf);
            if (pl_should_stop(o)) break;
            av_stats_add_drop(&o->stats, 1);
        }
    }

    v4l2_capture_stop(&cap);
    v4l2_capture_close(&cap);
    return NULL;

}

static void *video_encode_thread(void *arg)
{
    Orchestrator *o = (Orchestrator *)arg;
    const AppConfig *cfg = &o->cfg;

    EncoderMPP enc;
    if (encoder_mpp_init(&enc, cfg->width, cfg->height, cfg->fps,
                         cfg->bitrate, MPP_VIDEO_CodingAVC) != 0) {
        LOGE("[video_enc] encoder init failed");
        atomic_store(&o->pipeline_stop, 1);
        return NULL;
    }

     while (!pl_should_stop(o)) {
        void *item = NULL;
        int r = bq_pop(&o->raw_vq, &item);
        if (r == 0) break;
        if (r < 0) { av_stats_add_drop(&o->stats, 1); continue; }

        VideoFrame *vf = (VideoFrame *)item;

        uint8_t *pkt_data = NULL;
        size_t pkt_size = 0;
        bool key = false;

        int enc_ret = encoder_mpp_encode_packet(&enc, vf->data, vf->size,
                                                 &pkt_data, &pkt_size, &key);

        uint64_t vf_pts = vf->pts_us;
        free_video_frame(vf);

        if (enc_ret != 0 || !pkt_data || pkt_size == 0) continue;

        EncodedPacket *ep = (EncodedPacket *)calloc(1, sizeof(EncodedPacket));
        if (!ep) { free(pkt_data); continue; }
        ep->data = pkt_data;
        ep->size = pkt_size;
        ep->pts_us = vf_pts;
        ep->is_keyframe = key;

        av_stats_inc_video_frame(&o->stats);
        av_stats_add_enc_bytes(&o->stats, pkt_size);

        int pr = bq_push(&o->h264_q, ep);
        if (pr != 0) { free_encoded_packet(ep); break; }
    }

    encoder_mpp_deinit(&enc);
    return NULL;
}

static void *audio_capture_thread(void *arg)
{
    Orchestrator *o = (Orchestrator *)arg;
    const AppConfig *cfg = &o->cfg;

    AudioCapture ac;
    if (audio_capture_open(&ac, cfg->audio_device, cfg->sample_rate,
                           (int)cfg->channels) != 0) {
        LOGE("[audio_cap] open failed");
        atomic_store(&o->pipeline_stop, 1);
        return NULL;
    }

    uint64_t pts_us = rkav_now_monotonic_us();
    size_t chunk_bytes = (size_t)ac.frames_per_period * ac.bytes_per_frame;

    while (!pl_should_stop(o)) {
        uint8_t *buf = (uint8_t *)malloc(chunk_bytes);
        if (!buf) { av_stats_add_drop(&o->stats, 1); usleep(1000); continue; }

        ssize_t n = audio_capture_read(&ac, buf, chunk_bytes);
        if (n <= 0) {
            free(buf);
            if (!pl_should_stop(o)) usleep(1000);
            continue;
        }

         uint32_t frames = (uint32_t)(n / ac.bytes_per_frame);

        AudioChunk *chunk = (AudioChunk *)calloc(1, sizeof(AudioChunk));
        if (!chunk) { free(buf); av_stats_add_drop(&o->stats, 1); continue; }

        chunk->data = buf;
        chunk->bytes = (size_t)n;
        chunk->sample_rate = (int)ac.sample_rate;
        chunk->channels = ac.channels;
        chunk->bytes_per_sample = 2;
        chunk->frames = frames;
        chunk->pts_us = pts_us;

        pts_us += (uint64_t)frames * 1000000ULL / (uint64_t)ac.sample_rate;

        int pr = bq_push(&o->aud_q, chunk);
        if (pr != 0) { free_audio_chunk(chunk); break; }

        av_stats_inc_audio_chunk(&o->stats);
    }

    audio_capture_close(&ac);
    return NULL;

}

static void *h264_sink_thread(void *arg)
{
    Orchestrator *o = (Orchestrator *)arg;
    const AppConfig *cfg = &o->cfg;

    FILE *fp = fopen(cfg->output_path_h264, "wb");
    if (!fp) {
        LOGE("[h264_sink] open failed: %s", cfg->output_path_h264);
        atomic_store(&o->pipeline_stop, 1);
        return NULL;
    }

    uint64_t last_pts = 0;

    while (!pl_should_stop(o)) {
        void *item = NULL;
        int r = bq_pop(&o->h264_q, &item);
        if (r == 0) break;
        if (r < 0) continue;

        EncodedPacket *ep = (EncodedPacket *)item;
        if (last_pts && ep->pts_us > last_pts) {
            atomic_store(&o->video_pts_delta_us, ep->pts_us - last_pts);
        }
        last_pts = ep->pts_us;

        avsync_on_video(&o->avsync, ep->pts_us);

        if (ep->data && ep->size) {
            fwrite(ep->data, 1, ep->size, fp);
        }
        free_encoded_packet(ep);
    }

    fclose(fp);
    return NULL;
}

static void *pcm_sink_thread(void *arg)
{
    Orchestrator *o = (Orchestrator *)arg;
    const AppConfig *cfg = &o->cfg;

    FILE *fp = fopen(cfg->output_path_pcm, "wb");
    if (!fp) {
        LOGE("[pcm_sink] open failed: %s", cfg->output_path_pcm);
        atomic_store(&o->pipeline_stop, 1);
        return NULL;
    }

    uint64_t last_pts = 0;

    while (!pl_should_stop(o)) {
        void *item = NULL;
        int r = bq_pop(&o->aud_q, &item);
        if (r == 0) break;
        if (r < 0) continue;

        AudioChunk *ac = (AudioChunk *)item;
        if (last_pts && ac->pts_us > last_pts) {
            atomic_store(&o->audio_pts_delta_us, ac->pts_us - last_pts);
        }
        last_pts = ac->pts_us;

        avsync_on_audio(&o->avsync, ac->pts_us, ac->frames,
                        (uint32_t)ac->sample_rate);

        if (ac->data && ac->bytes) {
            fwrite(ac->data, 1, ac->bytes, fp);
        }
        free_audio_chunk(ac);
    }

    fclose(fp);
    return NULL;
}

static void *stats_thread(void *arg)
{
    Orchestrator *o = (Orchestrator *)arg;
    while (!pl_should_stop(o)) {
        sleep(1);
        av_stats_tick_print(&o->stats);

        size_t vq = bq_size(&o->raw_vq);
        size_t hq = bq_size(&o->h264_q);
        size_t aq = bq_size(&o->aud_q);
        LOGI("[Q] raw=%zu/%zu h264=%zu/%zu audio=%zu/%zu",
             vq, bq_capacity(&o->raw_vq),
             hq, bq_capacity(&o->h264_q),
             aq, bq_capacity(&o->aud_q));

        avsync_report_1s(&o->avsync, rkav_now_monotonic_us());
    }
    return NULL;
}

/* ============ public API ============ */

int pipeline_start(Orchestrator *o)
{
    int err = 0;

    err |= pthread_create(&o->th_stat,     NULL, stats_thread,         o);
    err |= pthread_create(&o->th_vcap,     NULL, video_capture_thread, o);
    err |= pthread_create(&o->th_venc,     NULL, video_encode_thread,  o);
    err |= pthread_create(&o->th_acap,     NULL, audio_capture_thread, o);
    err |= pthread_create(&o->th_h264sink, NULL, h264_sink_thread,     o);
    err |= pthread_create(&o->th_pcmsink,  NULL, pcm_sink_thread,      o);

    if (err) {
        LOGE("[pipeline] some thread creation failed");
        atomic_store(&o->pipeline_stop, 1);
        return -1;
    }
    return 0;
}

void pipeline_join(Orchestrator *o)
{
    pthread_join(o->th_vcap,     NULL);
    pthread_join(o->th_acap,     NULL);
    pthread_join(o->th_venc,     NULL);
    pthread_join(o->th_h264sink, NULL);
    pthread_join(o->th_pcmsink,  NULL);
    pthread_join(o->th_stat,     NULL);
}
