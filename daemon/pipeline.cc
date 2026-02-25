#include "pipeline.hpp"
#include "orchestrator.hpp"

extern "C" {
#include "lib/utils/log.h"
#include "lib/media/video/v4l2_capture.h"
#include "lib/media/video/encoder_mpp.h"
#include "lib/media/audio/audio_capture.h"
#include "include/rkav/types.h"
#include "include/rkav/time.h"
#include "plugins/sink_file/sink.h"
#include "lib/core/av_stats.h"
#include "lib/media/sync/avsync.h"
#include "include/rkav/bqueue.h"
}

#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <unistd.h>
#include <thread>
#include <functional>

/* ============ helper ============ */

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

static void video_capture_thread(Orchestrator& o)
{
    const AppConfig& cfg = o.config();

    V4L2Capture cap;
    if (v4l2_capture_open(&cap, cfg.video_device, cfg.width, cfg.height) != 0) {
        LOGE("[video_cap] open failed");
        o.requestStop();
        return;
    }
    if (v4l2_capture_start(&cap) != 0) {
        LOGE("[video_cap] start failed");
        v4l2_capture_close(&cap);
        o.requestStop();
        return;
    }

    uint64_t frame_id = 0;

    while (!o.shouldStop()) {
        int index = -1;
        void *data = nullptr;
        size_t len = 0;

        int ret = v4l2_capture_dqbuf(&cap, &index, &data, &len);
        if (ret == 1) { usleep(1000); continue; }
        if (ret < 0) {
            LOGE("[video_cap] dqbuf error");
            o.requestStop();
            break;
        }

        uint64_t pts = rkav_now_monotonic_us();

        auto *vf = static_cast<VideoFrame *>(calloc(1, sizeof(VideoFrame)));
        if (!vf) {
            v4l2_capture_qbuf(&cap, index);
            av_stats_add_drop(&o.stats(), 1);
            continue;
        }
        vf->data = static_cast<uint8_t *>(malloc(len));
        if (!vf->data) {
            free(vf);
            v4l2_capture_qbuf(&cap, index);
            av_stats_add_drop(&o.stats(), 1);
            continue;
        }

        memcpy(vf->data, data, len);
        vf->size = len;
        vf->w = cfg.width;
        vf->h = cfg.height;
        vf->stride = cfg.width;
        vf->pts_us = pts;
        vf->frame_id = frame_id++;

        v4l2_capture_qbuf(&cap, index);

        int pr = bq_push(&o.rawVideoQueue(), vf);
        if (pr != 0) {
            free_video_frame(vf);
            if (o.shouldStop()) break;
            av_stats_add_drop(&o.stats(), 1);
        }
    }

    v4l2_capture_stop(&cap);
    v4l2_capture_close(&cap);
}

static void video_encode_thread(Orchestrator& o)
{
    const AppConfig& cfg = o.config();

    EncoderMPP enc;
    if (encoder_mpp_init(&enc, cfg.width, cfg.height, cfg.fps,
                         cfg.bitrate, MPP_VIDEO_CodingAVC) != 0) {
        LOGE("[video_enc] encoder init failed");
        o.requestStop();
        return;
    }

    while (!o.shouldStop()) {
        void *item = nullptr;
        int r = bq_pop(&o.rawVideoQueue(), &item);
        if (r == 0) break;   // queue closed & empty
        if (r < 0) { av_stats_add_drop(&o.stats(), 1); continue; }

        auto *vf = static_cast<VideoFrame *>(item);

        uint8_t *pkt_data = nullptr;
        size_t pkt_size = 0;
        bool key = false;

        int enc_ret = encoder_mpp_encode_packet(&enc, vf->data, vf->size,
                                                 &pkt_data, &pkt_size, &key);
        uint64_t vf_pts = vf->pts_us;
        free_video_frame(vf);

        if (enc_ret != 0 || !pkt_data || pkt_size == 0) continue;

        auto *ep = static_cast<EncodedPacket *>(calloc(1, sizeof(EncodedPacket)));
        if (!ep) { free(pkt_data); continue; }
        ep->data = pkt_data;
        ep->size = pkt_size;
        ep->pts_us = vf_pts;
        ep->is_keyframe = key;

        av_stats_inc_video_frame(&o.stats());
        av_stats_add_enc_bytes(&o.stats(), pkt_size);

        int pr = bq_push(&o.h264Queue(), ep);
        if (pr != 0) { free_encoded_packet(ep); break; }
    }

    encoder_mpp_deinit(&enc);
}

static void audio_capture_thread(Orchestrator& o)
{
    const AppConfig& cfg = o.config();

    AudioCapture ac;
    if (audio_capture_open(&ac, cfg.audio_device, cfg.sample_rate,
                           static_cast<int>(cfg.channels)) != 0) {
        LOGE("[audio_cap] open failed");
        o.requestStop();
        return;
    }

    uint64_t pts_us = rkav_now_monotonic_us();
    size_t chunk_bytes = static_cast<size_t>(ac.frames_per_period) * ac.bytes_per_frame;

    while (!o.shouldStop()) {
        auto *buf = static_cast<uint8_t *>(malloc(chunk_bytes));
        if (!buf) { av_stats_add_drop(&o.stats(), 1); usleep(1000); continue; }

        ssize_t n = audio_capture_read(&ac, buf, chunk_bytes);
        if (n <= 0) {
            free(buf);
            if (!o.shouldStop()) usleep(1000);
            continue;
        }

        uint32_t frames = static_cast<uint32_t>(n / static_cast<ssize_t>(ac.bytes_per_frame));

        auto *chunk = static_cast<AudioChunk *>(calloc(1, sizeof(AudioChunk)));
        if (!chunk) { free(buf); av_stats_add_drop(&o.stats(), 1); continue; }

        chunk->data = buf;
        chunk->bytes = static_cast<size_t>(n);
        chunk->sample_rate = static_cast<int>(ac.sample_rate);
        chunk->channels = ac.channels;
        chunk->bytes_per_sample = 2;
        chunk->frames = frames;
        chunk->pts_us = pts_us;

        pts_us += static_cast<uint64_t>(frames) * 1000000ULL
                  / static_cast<uint64_t>(ac.sample_rate);

        int pr = bq_push(&o.audioQueue(), chunk);
        if (pr != 0) { free_audio_chunk(chunk); break; }

        av_stats_inc_audio_chunk(&o.stats());
    }

    audio_capture_close(&ac);
}

static void h264_sink_thread(Orchestrator& o)
{
    const AppConfig& cfg = o.config();

    FILE *fp = fopen(cfg.output_path_h264, "wb");
    if (!fp) {
        LOGE("[h264_sink] open failed: %s", cfg.output_path_h264);
        o.requestStop();
        return;
    }

    uint64_t last_pts = 0;

    while (!o.shouldStop()) {
        void *item = nullptr;
        int r = bq_pop(&o.h264Queue(), &item);
        if (r == 0) break;
        if (r < 0) continue;

        auto *ep = static_cast<EncodedPacket *>(item);
        if (last_pts && ep->pts_us > last_pts) {
            o.videoPtsDelta().store(ep->pts_us - last_pts, std::memory_order_relaxed);
        }
        last_pts = ep->pts_us;

        avsync_on_video(&o.avsync(), ep->pts_us);

        if (ep->data && ep->size) {
            fwrite(ep->data, 1, ep->size, fp);
        }
        free_encoded_packet(ep);
    }

    fclose(fp);
}

static void pcm_sink_thread(Orchestrator& o)
{
    const AppConfig& cfg = o.config();

    FILE *fp = fopen(cfg.output_path_pcm, "wb");
    if (!fp) {
        LOGE("[pcm_sink] open failed: %s", cfg.output_path_pcm);
        o.requestStop();
        return;
    }

    uint64_t last_pts = 0;

    while (!o.shouldStop()) {
        void *item = nullptr;
        int r = bq_pop(&o.audioQueue(), &item);
        if (r == 0) break;
        if (r < 0) continue;

        auto *ac = static_cast<AudioChunk *>(item);
        if (last_pts && ac->pts_us > last_pts) {
            o.audioPtsDelta().store(ac->pts_us - last_pts, std::memory_order_relaxed);
        }
        last_pts = ac->pts_us;

        avsync_on_audio(&o.avsync(), ac->pts_us, ac->frames,
                        static_cast<uint32_t>(ac->sample_rate));

        if (ac->data && ac->bytes) {
            fwrite(ac->data, 1, ac->bytes, fp);
        }
        free_audio_chunk(ac);
    }

    fclose(fp);
}

static void stats_print_thread(Orchestrator& o)
{
    while (!o.shouldStop()) {
        sleep(1);
        av_stats_tick_print(&o.stats());

        size_t vq = bq_size(&o.rawVideoQueue());
        size_t hq = bq_size(&o.h264Queue());
        size_t aq = bq_size(&o.audioQueue());
        LOGI("[Q] raw=%zu/%zu h264=%zu/%zu audio=%zu/%zu",
             vq, bq_capacity(&o.rawVideoQueue()),
             hq, bq_capacity(&o.h264Queue()),
             aq, bq_capacity(&o.audioQueue()));

        avsync_report_1s(&o.avsync(), rkav_now_monotonic_us());
    }
}

/* ============ public API ============ */

int pipeline_start(Orchestrator& orch)
{
    try {
        orch.pipeline_threads_.emplace_back(stats_print_thread,  std::ref(orch));
        orch.pipeline_threads_.emplace_back(video_capture_thread, std::ref(orch));
        orch.pipeline_threads_.emplace_back(video_encode_thread,  std::ref(orch));
        orch.pipeline_threads_.emplace_back(audio_capture_thread, std::ref(orch));
        orch.pipeline_threads_.emplace_back(h264_sink_thread,     std::ref(orch));
        orch.pipeline_threads_.emplace_back(pcm_sink_thread,      std::ref(orch));
    } catch (const std::exception& e) {
        LOGE("[pipeline] thread creation failed: %s", e.what());
        orch.requestStop();
        return -1;
    }
    return 0;
}

void pipeline_join(Orchestrator& orch)
{
    for (auto& t : orch.pipeline_threads_) {
        if (t.joinable()) t.join();
    }
    orch.pipeline_threads_.clear();
}