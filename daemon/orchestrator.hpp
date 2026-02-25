#pragma once

#include <mutex>
#include <atomic>
#include <string>
#include <thread>
#include <vector>

extern "C" {
#include "apps/app_config.h"
#include "lib/core/av_stats.h"
#include "lib/media/sync/avsync.h"
#include "include/rkav/bqueue.h"
}

enum class OrchState {
    Idle = 0,
    Running,
    Stopping,
};

class Orchestrator {
public:
    Orchestrator();
    ~Orchestrator();

    // 禁止拷贝
    Orchestrator(const Orchestrator&) = delete;
    Orchestrator& operator=(const Orchestrator&) = delete;

    int init(int argc, char** argv);

    // IPC 命令处理（返回 JSON 响应字符串）
    std::string start();
    std::string stop();
    std::string status();

    // Pipeline 线程访问
    bool shouldStop() const { return pipeline_stop_.load(std::memory_order_acquire); }
    void requestStop()      { pipeline_stop_.store(true, std::memory_order_release); }

    // 公开给 pipeline 线程的访问器
    const AppConfig& config() const { return cfg_; }
    AvStats& stats()   { return stats_; }
    AvSync&  avsync()  { return avsync_; }

    BQueue& rawVideoQueue() { return raw_vq_; }
    BQueue& h264Queue()     { return h264_q_; }
    BQueue& audioQueue()    { return aud_q_; }

    std::atomic<uint64_t>& videoPtsDelta() { return video_pts_delta_us_; }
    std::atomic<uint64_t>& audioPtsDelta() { return audio_pts_delta_us_; }

    // 线程句柄容器（pipeline 模块使用）
    std::vector<std::thread> pipeline_threads_;

private:
    OrchState state_ = OrchState::Idle;
    std::mutex mu_;

    AppConfig cfg_{};
    AvStats   stats_{};
    AvSync    avsync_{};

    BQueue raw_vq_{};
    BQueue h264_q_{};
    BQueue aud_q_{};

    std::atomic<bool>     pipeline_stop_{false};
    std::atomic<uint64_t> video_pts_delta_us_{0};
    std::atomic<uint64_t> audio_pts_delta_us_{0};
};