# S3-rk-av-daemon — Rockchip 音视频采集服务化框架

> **rkavd** 常驻进程 + **rkavctl** 命令行控制，基于 RK3568 / V4L2 / MPP / ALSA

---

## 目录

- [1. 项目概述](#1-项目概述)
- [2. 与 S2 的关系](#2-与-s2-的关系)
- [3. 系统架构](#3-系统架构)
  - [3.1 整体架构图](#31-整体架构图)
  - [3.2 状态机](#32-状态机)
  - [3.3 线程模型](#33-线程模型)
  - [3.4 数据流](#34-数据流)
- [4. 目录结构](#4-目录结构)
- [5. 模块详解](#5-模块详解)
  - [5.1 daemon/orchestrator — 状态机核心](#51-daemonorchestrator--状态机核心)
  - [5.2 daemon/pipeline — 数据面线程管理](#52-daemonpipeline--数据面线程管理)
  - [5.3 daemon/ipc_server — Unix Socket 服务端](#53-daemonipc_server--unix-socket-服务端)
  - [5.4 apps/rkavctl — 命令行客户端](#54-appsrkavctl--命令行客户端)
  - [5.5 lib/ — 底层硬件抽象库](#55-lib--底层硬件抽象库)
  - [5.6 include/rkav/ — 公共数据结构](#56-includerkav--公共数据结构)
  - [5.7 plugins/ — 输出插件](#57-plugins--输出插件)
  - [5.8 app/ — 配置管理](#58-app--配置管理)
- [6. IPC 协议规范](#6-ipc-协议规范)
- [7. 编译](#7-编译)
  - [7.1 前置依赖](#71-前置依赖)
  - [7.2 交叉编译](#72-交叉编译)
  - [7.3 板端本地编译](#73-板端本地编译)
  - [7.4 编译产物](#74-编译产物)
- [8. 部署与运行](#8-部署与运行)
  - [8.1 部署到开发板](#81-部署到开发板)
  - [8.2 启动 daemon](#82-启动-daemon)
  - [8.3 使用 rkavctl 控制](#83-使用-rkavctl-控制)
  - [8.4 后台运行](#84-后台运行)
  - [8.5 关闭 daemon](#85-关闭-daemon)
- [9. 命令行参数](#9-命令行参数)
  - [9.1 rkavd 参数](#91-rkavd-参数)
  - [9.2 rkavctl 命令](#92-rkavctl-命令)
- [10. 验收测试](#10-验收测试)
- [11. 实时指标说明](#11-实时指标说明)
- [12. 故障排查](#13-故障排查)
- [13. 关键设计决策](#14-关键设计决策)
- [14. 从 S2 迁移变更清单](#15-从-s2-迁移变更清单)
- [15. 后续演进路线 (S4+)](#16-后续演进路线-s4)

---

## 1. 项目概述

**S3-rk-av-daemon** 是一个面向 Rockchip RK3568 平台的**音视频采集、硬件编码、AV 同步监测**服务化框架。

核心能力：

| 能力 | 说明 |
|------|------|
| **V4L2 视频采集** | 支持 NV12/NV12M 多平面格式，MIPI CSI / USB Camera |
| **MPP 硬件编码** | H.264 硬编码，CBR 码率控制，支持自定义 fps/bitrate/gop |
| **ALSA 音频采集** | PCM S16LE，支持自定义采样率/声道数/chunk 大小 |
| **AV 同步监测** | 实时计算 A-V offset、drift、video/audio jitter (P50/P95) |
| **服务化架构** | daemon 常驻进程 + IPC 命令行控制，支持反复 start/stop |
| **优雅降级** | 音频设备不可用时自动切换为 video-only 模式 |

---

## 2. 与 S2 的关系

| 维度 | S2 (前代) | S3 (本项目) |
|------|-----------|-------------|
| 运行模式 | 一次性命令行程序 | daemon 常驻 + rkavctl 控制 |
| 入口 | `app/main.c` → `main()` 直接跑 | `daemon/rkavd_main.c` → IDLE 等命令 |
| 生命周期 | 启动→采集→退出 | 启动→IDLE→START→RUNNING→STOP→IDLE→... |
| 设备管理 | 启动即占设备 | START 才占设备，STOP 释放 |
| 外部接口 | 无 | Unix Domain Socket IPC |
| 底层库 | `lib/`, `include/rkav/`, `plugins/` | **完全复用**，零改动 |
| 故障处理 | 音频失败→全部停止 | 音频失败→降级，视频继续 |

**S2 的所有底层代码 (`lib/`, `include/`, `plugins/`, `app/app_config.*`) 在 S3 中完全不变。** S3 只是在上层增加了 daemon 骨架和 IPC 控制面。

---

## 3. 系统架构

### 3.1 整体架构图

```
                     用户终端
                        │
                  ┌─────┴─────┐
                  │  rkavctl   │  (命令行客户端)
                  │  start     │
                  │  stop      │
                  │  status    │
                  └─────┬─────┘
                        │ Unix Domain Socket
                        │ /tmp/rkavd.sock
                  ┌─────┴─────────────────────────────────────┐
                  │              rkavd (daemon)                 │
                  │                                            │
                  │  ┌──────────────────────────────────────┐  │
                  │  │         IPC Server (单线程)            │  │
                  │  │  accept → parse cmd → 调度 orch_xxx   │  │
                  │  └──────────────┬───────────────────────┘  │
                  │                 │                           │
                  │  ┌──────────────┴───────────────────────┐  │
                  │  │     Orchestrator (状态机 + mutex)      │  │
                  │  │  IDLE ←──→ RUNNING ←──→ STOPPING      │  │
                  │  └──────────────┬───────────────────────┘  │
                  │                 │                           │
                  │  ┌──────────────┴───────────────────────┐  │
                  │  │          Pipeline (数据面)             │  │
                  │  │                                       │  │
                  │  │  ┌──────────┐    ┌──────────┐        │  │
                  │  │  │ V4L2 Cap │───→│ MPP Enc  │──┐     │  │
                  │  │  └──────────┘    └──────────┘  │     │  │
                  │  │       raw_vq(8)     h264_q(64) │     │  │
                  │  │                                │     │  │
                  │  │  ┌──────────┐           ┌──────┴──┐  │  │
                  │  │  │ ALSA Cap │──────────→│ H264    │  │  │
                  │  │  └──────────┘           │ Sink    │  │  │
                  │  │       aud_q(256)        └─────────┘  │  │
                  │  │                         ┌─────────┐  │  │
                  │  │                         │ PCM     │  │  │
                  │  │                         │ Sink    │  │  │
                  │  │                         └─────────┘  │  │
                  │  │                         ┌─────────┐  │  │
                  │  │                         │ Stats   │  │  │
                  │  │                         │ Thread  │  │  │
                  │  │                         └─────────┘  │  │
                  │  └──────────────────────────────────────┘  │
                  └────────────────────────────────────────────┘
                        │              │              │
                   /dev/video0    ALSA hw:X,Y    output.h264
                                                 output.pcm
```

### 3.2 状态机

```
                  rkavctl start          rkavctl stop
         ┌───────────────────┐   ┌──────────────────────┐
         │                   ▼   │                       ▼
      ┌──────┐          ┌──────────┐            ┌───────────┐
      │ IDLE │          │ RUNNING  │            │ STOPPING  │
      │      │◄─────────│          │◄───────────│           │
      └──────┘          └──────────┘            └───────────┘
         ▲                                           │
         └───────────────────────────────────────────┘
                    pipeline 全部 join 完毕
```

| 状态 | 说明 | 设备占用 |
|------|------|---------|
| `IDLE` | daemon 启动后的初始状态，不采集、不编码 | 无 |
| `RUNNING` | 6 个 pipeline 线程正在工作 | V4L2 + ALSA + MPP |
| `STOPPING` | 正在通知线程退出并 join | 释放中 |

### 3.3 线程模型

```
rkavd 进程
├── main thread          → signal handler + 启动入口
├── IPC server thread    → accept 循环（串行处理所有命令）
│
│  以下 6 个线程仅在 RUNNING 状态存在：
├── video_capture_thread → V4L2 dequeue → 写入 raw_vq
├── video_encode_thread  → raw_vq → MPP 编码 → 写入 h264_q
├── audio_capture_thread → ALSA read → 写入 aud_q
├── h264_sink_thread     → h264_q → 写文件 + avsync_on_video
├── pcm_sink_thread      → aud_q  → 写文件 + avsync_on_audio
└── stats_thread         → 每秒打印 fps/bitrate/queue/avsync
```

**关键设计：所有 start/stop/status 命令都在 IPC server 的同一个线程中串行处理，不存在并发状态转换问题。**

### 3.4 数据流

```
视频链路：
  /dev/video0 → V4L2 dqbuf → VideoFrame → [raw_vq] → MPP encode
    → EncodedPacket → [h264_q] → fwrite(output.h264) + avsync_on_video()

音频链路：
  ALSA hw:X,Y → snd_pcm_readi → AudioChunk → [aud_q]
    → fwrite(output.pcm) + avsync_on_audio()

统计线路：
  stats_thread → 每秒 atomic_exchange → 打印 fps/bitrate/drops/queue/avsync
```

---

## 4. 目录结构

```
S3-rk-av-daemon/
│
├── Makefile                              # 双目标构建：rkavd + rkavctl
├── README.md                             # 本文档
│
├── daemon/                               # ★ S3 新增：守护进程
│   ├── rkavd_main.c                      #   daemon 入口（信号处理 + IPC 启动）
│   ├── orchestrator.h                    #   状态机定义（IDLE/RUNNING/STOPPING）
│   ├── orchestrator.c                    #   状态机实现（start/stop/status）
│   ├── pipeline.h                        #   pipeline 线程管理接口
│   ├── pipeline.c                        #   6 个数据面线程（从 S2 main.c 迁移）
│   ├── ipc_server.h                      #   Unix socket 服务端接口
│   └── ipc_server.c                      #   Unix socket 服务端实现
│
├── apps/                                 # ★ S3 新增：客户端工具
│   └── rkavctl/
│       ├── main.c                        #   rkavctl 入口（解析命令 + 调用 IPC）
│       ├── ipc_client.h                  #   Unix socket 客户端接口
│       └── ipc_client.c                  #   Unix socket 客户端实现
│
├── app/                                  # 配置管理（沿用 S2，未修改）
│   ├── app_config.h                      #   AppConfig 结构体定义
│   └── app_config.c                      #   命令行参数解析 + 默认值
│
├── include/rkav/                         # 公共头文件（沿用 S2，未修改）
│   ├── types.h                           #   VideoFrame / AudioChunk / EncodedPacket
│   ├── bqueue.h                          #   BQueue 阻塞队列接口
│   └── time.h                            #   rkav_now_monotonic_us()
│
├── lib/                                  # 底层硬件抽象库（沿用 S2，未修改）
│   ├── core/
│   │   ├── av_stats.h                    #   AvStats 原子计数器
│   │   └── av_stats.c                    #   每秒统计打印
│   ├── media/
│   │   ├── video/
│   │   │   ├── v4l2_capture.h            #   V4L2 采集接口
│   │   │   ├── v4l2_capture.c            #   V4L2 实现（mmap 多平面）
│   |   │   ├── encoder_mpp.h             #   MPP 编码器接口
│   │   │   └── encoder_mpp.c             #   MPP 实现（H.264 CBR）
│   │   ├── audio/
│   │   │   ├── audio_capture.h           #   ALSA 采集接口
│   │   │   └── audio_capture.c           #   ALSA 实现（S16LE PCM）
│   │   ├── buffer/
│   │   │   └── bqueue.c                  #   BQueue 阻塞队列实现
│   │   └── sync/
│   │       ├── avsync.h                  #   AV 同步分析接口
│   │       └── avsync.c                  #   offset/drift/jitter 计算
│   └── utils/
│       ├── log.h                         #   LOGI/LOGW/LOGE 日志宏
│       ├── log.c                         #   日志实现（带时间戳）
│       └── time.c                        #   CLOCK_MONOTONIC 时间函数
│
├── plugins/                              # 输出插件（沿用 S2，未修改）
│   └── sink_file/
│       ├── sink.h                        #   EncSink 接口（file / pipe_ffmpeg）
│       └── sink.c                        #   文件落地实现
│
└── test_s3.sh                            # 验收测试脚本（20 次 start/stop 循环）
```

---

## 5. 模块详解

### 5.1 daemon/orchestrator — 状态机核心

**职责**：管理整个 daemon 的生命周期状态，协调 pipeline 的创建和销毁。

| 函数 | 说明 |
|------|------|
| `orch_init()` | 初始化 mutex、加载 AppConfig、设置初始状态 IDLE |
| `orch_destroy()` | 如果 RUNNING 则先 stop，销毁 mutex |
| `orch_start()` | IDLE→RUNNING：初始化队列/stats/avsync → `pipeline_start()` |
| `orch_stop()` | RUNNING→STOPPING→IDLE：设 `pipeline_stop`=1 → `bq_close()` → `pipeline_join()` → 销毁队列 |
| `orch_status()` | 读取当前状态 + 原子统计快照，返回 JSON |

**关键**：`orch_start/stop/status` 都在 IPC server 的同一线程中串行调用，用 `pthread_mutex_t mu` 保护状态转换安全。

### 5.2 daemon/pipeline — 数据面线程管理

**职责**：管理 6 个数据面线程的创建和 join。线程函数从 S2 的 `app/main.c` 迁移而来。

**与 S2 的区别**：

| S2 (原) | S3 (现) |
|---------|---------|
| 全局变量 `g_stop` | `o->pipeline_stop` (Orchestrator 成员) |
| 全局变量 `g_raw_vq` | `o->raw_vq` |
| 全局变量 `g_stats` | `o->stats` |
| 全局变量 `g_avsync` | `o->avsync` |
| 线程参数 `ThreadArgs` (只含 cfg) | 线程参数直接传 `Orchestrator *o` |
| 音频失败 → `request_stop()` 杀全部 | 音频失败 → 标记 `audio_available=0`，pipeline 继续 |

### 5.3 daemon/ipc_server — Unix Socket 服务端

**职责**：在 `/tmp/rkavd.sock` 上监听客户端连接，解析命令，调用 Orchestrator 相应方法。

**工作流程**：
```
1. unlink 旧 socket → socket() → bind() → listen()
2. 循环：
   accept() (1 秒超时)
   → read(cmd)
   → switch(cmd): START → orch_start()
                   STOP  → orch_stop()
                   STATUS → orch_status()
   → write(resp)
   → close(client_fd)
3. 收到 SIGINT/SIGTERM → g_ipc_stop=1 → 退出循环
```

**设计要点**：
- accept 设置 1 秒超时（`SO_RCVTIMEO`），以便定期检查退出标志
- 单线程串行处理，天然保证不会并发 start/stop

### 5.4 apps/rkavctl — 命令行客户端

**职责**：用户通过命令行发送 start/stop/status 命令给 rkavd。

**实现**：极简 Unix socket 客户端，connect → write cmd → read resp → print → exit。

不链接 MPP/ALSA 库，编译产物很小。

### 5.5 lib/ — 底层硬件抽象库

从 S2 **原封不动**复用，包含：

| 模块 | 文件 | 说明 |
|------|------|------|
| **V4L2 采集** | `lib/media/video/v4l2_capture.c` | 多平面 mmap，支持 NV12/NV12M |
| **MPP 编码** | `lib/media/video/encoder_mpp.c` | Rockchip MPP H.264 硬编码 |
| **ALSA 采集** | `lib/media/audio/audio_capture.c` | PCM S16LE，条件编译（无 ALSA 头文件时 stub） |
| **阻塞队列** | `lib/media/buffer/bqueue.c` | 有界阻塞队列，pthread mutex + cond |
| **AV 同步** | `lib/media/sync/avsync.c` | offset、drift (ms/s)、jitter P50/P95 |
| **统计** | `lib/core/av_stats.c` | 原子计数器，每秒 exchange 并打印 |
| **时间** | `lib/utils/time.c` | `CLOCK_MONOTONIC` 微秒时间戳 |
| **日志** | `lib/utils/log.c` | 带时间戳的 `LOGI/LOGW/LOGE` |

### 5.6 include/rkav/ — 公共数据结构

| 头文件 | 定义内容 |
|--------|---------|
| `types.h` | `VideoFrame`（含 data/size/w/h/stride/pts_us/frame_id） |
|           | `AudioChunk`（含 data/bytes/sample_rate/channels/frames/pts_us） |
|           | `EncodedPacket`（含 data/size/pts_us/is_keyframe） |
| `bqueue.h` | `BQueue` 结构体 + `bq_init/push/pop/close/destroy` 接口 |
| `time.h` | `rkav_now_monotonic_us()` 函数声明 |

### 5.7 plugins/ — 输出插件

| 插件 | 说明 |
|------|------|
| `sink_file` | 当前唯一实现：fopen → fwrite → fclose |
| `sink_pipe_ffmpeg` | 预留接口，后续实现 RTMP/推流（`popen(ffmpeg)` ） |

### 5.8 app/ — 配置管理

| 文件 | 说明 |
|------|------|
| `app_config.h` | `AppConfig` 结构体：video/audio/output 所有参数 |
| `app_config.c` | 默认值加载 + `getopt_long` 命令行解析 + 参数打印 |

---

## 6. IPC 协议规范

**传输层**：Unix Domain Socket（`SOCK_STREAM`），路径 `/tmp/rkavd.sock`

**协议格式**：纯文本，一问一答。

### 请求

```
<COMMAND>\n
```

| 命令 | 说明 |
|------|------|
| `START` | 启动 pipeline（初始化队列 → 创建线程 → 采集编码） |
| `STOP` | 停止 pipeline（通知线程退出 → join → 销毁队列 → 释放设备） |
| `STATUS` | 查询当前状态和实时指标 |

### 响应

```
<OK|ERR> <JSON>\n
```

### 响应示例

```json
// STATUS — IDLE 状态
OK {"state":"IDLE"}

// START — 成功
OK {"state":"RUNNING"}

// START — 已经在运行
ERR {"msg":"already running"}

// STATUS — RUNNING 状态
OK {"state":"RUNNING","audio":"ok","fps":30,"bitrate_kbps":1985,"drops":0,"queue_depth":{"raw_v":1,"h264":3,"audio":8},"video_pts_delta_us":33333,"audio_pts_delta_us":20000,"av_offset_ms":1.20}

// STATUS — RUNNING 但音频不可用
OK {"state":"RUNNING","audio":"unavailable","fps":30,"bitrate_kbps":1985,"drops":0,"queue_depth":{"raw_v":2,"h264":5,"audio":0},"video_pts_delta_us":33333,"audio_pts_delta_us":0,"av_offset_ms":0.00}

// STOP — 成功
OK {"state":"IDLE"}

// STOP — 已经停了
ERR {"msg":"not running"}
```

---

## 7. 编译

### 7.1 前置依赖

| 依赖 | 用途 | 来源 |
|------|------|------|
| `aarch64-buildroot-linux-gnu-gcc` | 交叉编译器 | Rockchip SDK Buildroot |
| `libpthread` | 多线程 | glibc (sysroot) |
| `libasound` (ALSA) | 音频采集 | sysroot / `alsa-lib-dev` |
| `librockchip_mpp` | MPP 硬件编码 | sysroot / Rockchip SDK |
| `librt` | POSIX timer | glibc (sysroot) |

### 7.2 交叉编译（在 PC 上编译，部署到板子）

```bash
# 加载 Buildroot 环境（如果有 environment-setup 脚本）
source ~/rk3568_linux_sdk/buildroot/output/rockchip_atk_dlrk3568/host/environment-setup

# 编译
cd S3-rk-av-daemon/
make

# 或者手动指定 SDK 路径
make SDK_OUT=~/rk3568_linux_sdk/buildroot/output/rockchip_atk_dlrk3568
```

### 7.3 板端本地编译（直接在 RK3568 上编译）

```bash
# 确保板子上有 gcc、alsa-dev、mpp-dev
cd S3-rk-av-daemon/
make CC=gcc SYSROOT=/
```

### 7.4 编译产物

```bash
$ ls -la bin/
-rwxr-xr-x  1 user user  128K  rkavd      # daemon (链接 mpp/alsa/pthread)
-rwxr-xr-x  1 user user   16K  rkavctl    # 客户端 (只链接 libc)
```

清理编译产物：

```bash
make clean
```

---

## 8. 部署与运行

### 8.1 部署到开发板

```bash
# 从 PC 传到板子
scp bin/rkavd bin/rkavctl root@<板子IP>:/usr/local/bin/
ssh root@<板子IP> "chmod +x /usr/local/bin/rkavd /usr/local/bin/rkavctl"
```

### 8.2 启动 daemon

```bash
# 基本启动（使用默认参数）
rkavd

# 指定参数启动
rkavd --video-dev /dev/video0 --size 1280x720 --fps 30 --bitrate 2000000 --audio-dev hw:1,0

# 启动后输出：
# [INFO] ========================================
# [INFO]   rkavd (S3) starting...
# [INFO] ========================================
# [INFO] [CFG] video: dev=/dev/video0 size=1280x720 fps=30 bitrate=2000000 ...
# [INFO] [rkavd] state=IDLE, waiting for commands on /tmp/rkavd.sock
# [INFO] [ipc] listening on /tmp/rkavd.sock
```

**此时 daemon 处于 IDLE 状态，不占用任何设备资源。**

### 8.3 使用 rkavctl 控制

```bash
# 查看状态
$ rkavctl status
OK {"state":"IDLE"}

# 开始采集编码
$ rkavctl start
OK {"state":"RUNNING"}

# 等几秒后查看实时指标
$ rkavctl status
OK {"state":"RUNNING","audio":"ok","fps":30,"bitrate_kbps":1985,"drops":0,"queue_depth":{"raw_v":1,"h264":3,"audio":8},"video_pts_delta_us":33333,"audio_pts_delta_us":20000,"av_offset_ms":1.20}

# 停止采集
$ rkavctl stop
OK {"state":"IDLE"}

# 可以反复 start/stop，不需要重启 daemon
```

### 8.4 后台运行

```bash
# 方式 1：nohup
nohup rkavd --audio-dev hw:1,0 > /var/log/rkavd.log 2>&1 &

# 方式 2：systemd service（推荐生产环境）
cat > /etc/systemd/system/rkavd.service << 'EOF'
[Unit]
Description=RK AV Daemon
After=network.target

[Service]
Type=simple
ExecStart=/usr/local/bin/rkavd --video-dev /dev/video0 --audio-dev hw:1,0
Restart=on-failure
RestartSec=3

[Install]
WantedBy=multi-user.target
EOF

systemctl daemon-reload
systemctl enable rkavd
systemctl start rkavd
```

### 8.5 关闭 daemon

```bash
# 方式 1：Ctrl+C（前台运行时）

# 方式 2：发信号
kill $(pidof rkavd)

# 方式 3：systemd
systemctl stop rkavd
```

daemon 收到 SIGINT/SIGTERM 后会：
1. 如果 RUNNING → 先 stop pipeline → join 所有线程 → 释放设备
2. 关闭 IPC socket
3. 清理 `/tmp/rkavd.sock`
4. 正常退出

---

## 9. 命令行参数

### 9.1 rkavd 参数

| 参数 | 默认值 | 说明 |
|------|--------|------|
| `--video-dev <path>` | `/dev/video0` | V4L2 设备节点 |
| `--size <WxH>` | `1280x720` | 采集分辨率 |
| `--fps <n>` | `30` | 视频帧率 |
| `--bitrate <bps>` | `2000000` | 编码码率 (bits/sec) |
| `--audio-dev <name>` | `hw:0,0` | ALSA 设备名（用 `arecord -l` 查看） |
| `--sample-rate <hz>` | `48000` | 音频采样率 |
| `--channels <n>` | `2` | 音频声道数 |
| `--out-h264 <path>` | `output.h264` | H.264 输出文件路径 |
| `--out-pcm <path>` | `output.pcm` | PCM 输出文件路径 |
| `--sec <n>` | `0` (无限) | 自动停止秒数（0=不自动停止） |

### 9.2 rkavctl 命令

```
Usage: rkavctl <command>

Commands:
  start    启动采集/编码 pipeline
  stop     停止 pipeline，释放设备
  status   查看实时指标（JSON 格式）
```

**退出码**：
- `0` — 成功（响应以 `OK` 开头）
- `1` — 失败（响应以 `ERR` 开头，或连接失败）

---

## 10. 验收测试

项目包含自动化测试脚本 `test_s3.sh`，执行 20 次 start/stop 循环验证稳定性。

### 运行方法

```bash
chmod +x test_s3.sh

# 使用默认参数
./test_s3.sh

# 指定设备参数（参数会透传给 rkavd）
./test_s3.sh --video-dev /dev/video0 --audio-dev hw:1,0 --fps 30
```

### 测试流程

```
对于每个 cycle (1..20):
  1. rkavctl start  → 检查响应包含 "RUNNING"
  2. sleep 2s       → 让 pipeline 跑起来
  3. rkavctl status → 检查响应包含 "RUNNING"
  4. rkavctl stop   → 检查响应包含 "IDLE"
  5. 检查 rkavd 进程还活着（没崩溃）
  6. sleep 0.5s
```

### 预期输出

```
=== Starting rkavd ===
rkavd started (PID=1234)

Initial status: OK {"state":"IDLE"}
--- Cycle 1/20 ---
  start  -> OK {"state":"RUNNING"}
  status -> OK {"state":"RUNNING","audio":"ok","fps":30,...}
  stop   -> OK {"state":"IDLE"}
  OK
...
--- Cycle 20/20 ---
  start  -> OK {"state":"RUNNING"}
  status -> OK {"state":"RUNNING","audio":"ok","fps":30,...}
  stop   -> OK {"state":"IDLE"}
  OK

========================================
  Results: 20/20 passed, 0 failed
========================================
Shutting down rkavd...
Done.
```

### 验收标准

| 项目 | 标准 |
|------|------|
| 初始状态 | `rkavd` 启动后 status 返回 `IDLE` |
| start | 返回 `RUNNING`，终端日志开始刷新 |
| status | 返回 `RUNNING` + fps/bitrate/queue 等实时数据 |
| stop | 返回 `IDLE`，设备释放，日志停止 |
| 稳定性 | 20 次 start/stop 循环，0 次崩溃 |
| 进程存活 | 每次 stop 后 daemon 进程仍然存活 |

---

## 11. 实时指标说明

`rkavctl status` 在 RUNNING 状态下返回的 JSON 字段：

| 字段 | 类型 | 单位 | 说明 |
|------|------|------|------|
| `state` | string | — | `"IDLE"` 或 `"RUNNING"` |
| `audio` | string | — | `"ok"` 或 `"unavailable"` |
| `fps` | int | frames/sec | 当前秒视频编码帧数 |
| `bitrate_kbps` | int | kbps | 当前秒编码输出码率 |
| `drops` | int | count | 当前秒丢帧/丢包数 |
| `queue_depth.raw_v` | int | count | 原始视频帧队列占用 / 容量 8 |
| `queue_depth.h264` | int | count | 编码后队列占用 / 容量 64 |
| `queue_depth.audio` | int | count | 音频队列占用 / 容量 256 |
| `video_pts_delta_us` | int | μs | 相邻两个视频帧的 PTS 间隔 |
| `audio_pts_delta_us` | int | μs | 相邻两个音频 chunk 的 PTS 间隔 |
| `av_offset_ms` | float | ms | 音视频 PTS 偏移（正=音频超前） |

daemon 日志中还会额外打印（每秒一次）：

| 日志标签 | 内容 |
|---------|------|
| `[STAT]` | `video_fps` / `enc_bitrate` / `audio_chunks_per_sec` / `drop_count` |
| `[Q]` | 三个队列的 `size/capacity` |
| `[PTS]` | `video_delta` / `audio_delta`（毫秒） |
| `[AVSYNC]` | `av_offset_ms` / `drift_msps` / `v_jitter P50/P95` / `a_jitter P50/P95` |

---



## 12. 故障排查

### 连接失败

```
$ rkavctl status
Failed to connect to rkavd. Is it running?
```

**排查**：

```bash
# 1. 检查 daemon 是否在跑
ps aux | grep rkavd

# 2. 检查 socket 文件
ls -la /tmp/rkavd.sock

# 3. 如果 socket 残留但进程不在，手动清理
rm -f /tmp/rkavd.sock

# 4. 重新启动 daemon
rkavd &
```

### bind 失败

```
[ERROR] [ipc] bind() failed: Address already in use
```

**解决**：

```bash
rm -f /tmp/rkavd.sock
# daemon 代码中 unlink 应该已经处理了这个，如果仍出现说明上次没有正常退出
```

### 视频设备打开失败

```
[ERROR] [video_cap] open failed
```

**排查**：

```bash
# 确认设备节点
ls /dev/video*

# 确认没被其他进程占用
fuser /dev/video0

# 确认内核驱动加载
dmesg | grep -i "rkisp\|video\|csi"
```

### 循环 start/stop 第 N 次崩溃

**最常见原因**：队列或 avsync 没有完全重置

```bash
# 用 GDB 调试
gdb ./bin/rkavd
(gdb) run --video-dev /dev/video0 --audio-dev hw:1,0
# 另一个终端反复 rkavctl start && sleep 2 && rkavctl stop
# 崩溃后：
(gdb) bt              # 查看调用栈
(gdb) info threads    # 查看所有线程状态
(gdb) thread 3        # ���换到可疑线程
(gdb) bt              # 查看该线程调用栈
```

**重点检查**：
- `orch_stop()` 中 `bq_destroy()` 是否在 `pipeline_join()` 之后
- `orch_start()` 中 `bq_init()` 是否在 `pipeline_start()` 之前
- `avsync_deinit()` 和 `avsync_init()` 是否每次 stop/start 都配对调用

### 查看完整日志

```bash
# 前台运行直接看终端输出

# 后台运行查看日志
tail -f /var/log/rkavd.log

# 过滤特定模块
tail -f /var/log/rkavd.log | grep "\[AVSYNC\]"
tail -f /var/log/rkavd.log | grep "\[STAT\]"
tail -f /var/log/rkavd.log | grep "\[ipc\]"
```

---

## 13. 关键设计决策

### 为什么用 mutex 保护状态转换而不是纯 atomic？

S2 只有一条路径（跑→停），一个 `atomic_int g_stop` 就够了。S3 要反复 `IDLE → RUNNING → IDLE`，且 start/stop 可能几乎同时到达（两个终端各发一个 rkavctl），必须用 mutex 保证状态转换的原子性和顺序。

### 为什么 pipeline_stop 和 ipc_stop 分开？

```
o->pipeline_stop  → 仅控制 6 个数据面线程
g_ipc_stop        → 仅控制 IPC accept 循环

rkavctl stop  → 只设 pipeline_stop=1，IPC server 继续监听等待下一条命令
Ctrl+C/kill   → 设 g_ipc_stop=1，退出 IPC 循环，然后 orch_destroy() 清理 pipeline
```

### 为什么 IPC server 是单线程？

这是 Orchestrator 串行化设计的核心：所有控制面操作（start/stop/status）在同一个线程、同一个循环中处理，永远不会并发进入 `orch_start` 和 `orch_stop`，避免了复杂的锁设计。

### 队列容量选择

| 队列 | 容量 | 理由 |
|------|------|------|
| `raw_vq` | 8 | 原始帧很大（1280×720×1.5 ≈ 1.3MB），小容量控内存 |
| `h264_q` | 64 | 编码后帧很小（几十 KB），大容量吸收突发 |
| `aud_q` | 256 | 音频 chunk 很小（几百 B），大容量防止 xrun |

---

## 14. 从 S2 迁移变更清单

| # | 操作 | S2 文件 | S3 文件 | 改动量 |
|---|------|---------|---------|--------|
| 1 | 删除 | `app/main.c` | — | 整个文件（逻辑搬到 pipeline.c） |
| 2 | 不变 | `app/app_config.c/.h` | 同路径 | 0 行 |
| 3 | 不变 | `lib/**` 全部文件 | 同路径 | 0 行 |
| 4 | 不变 | `include/rkav/**` | 同路径 | 0 行 |
| 5 | 不变 | `plugins/sink_file/**` | 同路径 | 0 行 |
| 6 | 新增 | — | `daemon/orchestrator.h/.c` | ~200 行 |
| 7 | 新增 | — | `daemon/pipeline.h/.c` | ~350 行 |
| 8 | 新增 | — | `daemon/ipc_server.h/.c` | ~120 行 |
| 9 | 新增 | — | `daemon/rkavd_main.c` | ~50 行 |
| 10 | 新增 | — | `apps/rkavctl/ipc_client.h/.c` | ~60 行 |
| 11 | 新增 | — | `apps/rkavctl/main.c` | ~50 行 |
| 12 | 修改 | `Makefile` | `Makefile` | 双目标构建 |
| 13 | 新增 | — | `test_s3.sh` | ~80 行 |

**总结**：底层库零改动，新增 ~910 行控制面代码。

---

## 15. 后续演进路线 (S4+)

| 阶段 | 目标 | 说明 |
|------|------|------|
| **S4** | 多路订阅 | 多个客户端 connect，每个可独立 subscribe 视频/音频/stats 流 |
| **S5** | RTMP/推流 | 实现 `ENC_SINK_PIPE_FFMPEG`，`rkavctl start --sink rtmp://...` |
| **S6** | 动态配置 | 运行时修改 bitrate/fps/分辨率，不需要 stop |
| **S7** | Web 控制台 | HTTP API + 简单网页，查看实时预览和统计图表 |
| **S8** | 多路输入 | 支持多个 camera + 多路音频，独立 pipeline 管理 |