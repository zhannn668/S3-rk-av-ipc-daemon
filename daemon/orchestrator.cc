#include "orchestrator.hpp"
#include "pipeline.hpp"

extern "C" {
#include "lib/utils/log.h"
}

#include <cstring>
#include <cstdio>
#include <sstream>

Orchestrator::Orchestrator() = default;

Orchestrator::~Orchestrator() {
    if (state_ == OrchState::Running) {
        stop();
    }
}

int Orchestrator::init(int argc, char** argv) {
    state_ = OrchState::Idle;
    pipeline_stop_.store(false);
    video_pts_delta_us_.store(0);
    audio_pts_delta_us_.store(0);

    app_config_load_default(&cfg_);
    if (argc > 1) {
        if (app_config_parse_args(&cfg_, argc, argv) != 0) {
            app_config_print_usage(argv[0]);
            return -1;
        }
    }
    app_config_print_summary(&cfg_);
    return 0;
}

std::string Orchestrator::start() {
    std::lock_guard<std::mutex> lock(mu_);

    if (state_ == OrchState::Running) {
        return "ERR {\"msg\":\"already running\"}\n";
    }

    LOGI("[orch] starting pipeline...");

    av_stats_init(&stats_);
    avsync_init(&avsync_, cfg_.fps);
    pipeline_stop_.store(false);
    video_pts_delta_us_.store(0);
    audio_pts_delta_us_.store(0);

    if (bq_init(&raw_vq_, 8) != 0 ||
        bq_init(&h264_q_, 64) != 0 ||
        bq_init(&aud_q_, 256) != 0) {
        return "ERR {\"msg\":\"queue init failed\"}\n";
    }

    if (pipeline_start(*this) != 0) {
        bq_destroy(&raw_vq_);
        bq_destroy(&h264_q_);
        bq_destroy(&aud_q_);
        return "ERR {\"msg\":\"pipeline start failed\"}\n";
    }

    state_ = OrchState::Running;
    LOGI("[orch] pipeline started");
    return "OK {\"state\":\"RUNNING\"}\n";
}

std::string Orchestrator::stop() {
    std::lock_guard<std::mutex> lock(mu_);

    if (state_ != OrchState::Running) {
        return "ERR {\"msg\":\"not running\"}\n";
    }

    LOGI("[orch] stopping pipeline...");
    state_ = OrchState::Stopping;

    pipeline_stop_.store(true);
    bq_close(&raw_vq_);
    bq_close(&h264_q_);
    bq_close(&aud_q_);

    pipeline_join(*this);

    bq_destroy(&raw_vq_);
    bq_destroy(&h264_q_);
    bq_destroy(&aud_q_);

    avsync_deinit(&avsync_);

    state_ = OrchState::Idle;
    LOGI("[orch] pipeline stopped, back to IDLE");
    return "OK {\"state\":\"IDLE\"}\n";
}

std::string Orchestrator::status() {
    std::lock_guard<std::mutex> lock(mu_);

    if (state_ != OrchState::Running) {
        return "OK {\"state\":\"IDLE\"}\n";
    }

    /* 原子读统计快照（不 exchange，stats_thread 会周期 exchange） */
    uint64_t fps       = rkav_atomic_load_u64(&stats_.video_frames);
    uint64_t enc_bytes = rkav_atomic_load_u64(&stats_.enc_bytes);
    uint64_t drops     = rkav_atomic_load_u64(&stats_.drop_count);

    size_t vq = bq_size(&raw_vq_);
    size_t hq = bq_size(&h264_q_);
    size_t aq = bq_size(&aud_q_);

    uint64_t vd = video_pts_delta_us_.load();
    uint64_t ad = audio_pts_delta_us_.load();

    /* av_offset 从 avsync 读 */
    double av_off_ms = 0.0;
    pthread_mutex_lock(&avsync_.mu);
    if (avsync_.offset_locked) {
        av_off_ms = static_cast<double>(avsync_.offset_us) / 1000.0;
    }
    pthread_mutex_unlock(&avsync_.mu);

    char buf[1024];
    snprintf(buf, sizeof(buf),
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

    return std::string(buf);
}