# S3.1-rk-av-ipc-daemon-cpp — Rockchip 音视频采集服务化框架 (C++ 重构版)

> **rkavd** 常驻进程 + **rkavctl** 命令行控制，基于 RK3568 / V4L2 / MPP / ALSA
>
> **S3.1 = S3 架构 + C++ 控制面重构**，遵循嵌入式 IPC 行业主流实践：**C 写底层驱动，C++ 写控制端**

---

## 目录

- [1. 项目概述](#1-项目概述)
- [2. 版本演进](#2-版本演进)
- [3. C/C++ 分层架构](#3-cc-分层架构)
  - [3.1 分层策略](#31-分层策略)
  - [3.2 整体架构图](#32-整体架构图)
  - [3.3 状态机](#33-状态机)
  - [3.4 线程模型](#34-线程模型)
  - [3.5 数据流](#35-数据流)
- [4. 目录结构](#4-目录结构)
- [5. 模块详解](#5-模块详解)
  - [5.1 daemon/ — C++ 控制面](#51-daemon--c-控制面)
  - [5.2 apps/ — C++ 客户端](#52-apps--c-客户端)
  - [5.3 lib/ — C 底层硬件抽象库](#53-lib--c-底层硬件抽象库)
  - [5.4 include/rkav/ — 公共数据结构](#54-includerkav--公共数据结构)
  - [5.5 plugins/ — 输出插件](#55-plugins--输出插件)
- [6. IPC 协议规范](#6-ipc-协议规范)
- [7. 编译](#7-编译)
  - [7.1 前置依赖](#71-前置依赖)
  - [7.2 交叉编译](#72-交叉编译)
  - [7.3 本机编译（语法检查）](#73-本机编译语法检查)
  - [7.4 编译产物](#74-编译产物)
  - [7.5 清理与重建](#75-清理与重建)
- [8. 部署与运行](#8-部署与运行)
  - [8.1 部署到开发板](#81-部署到开发板)
  - [8.2 启动 daemon](#82-启动-daemon)
  - [8.3 使用 rkavctl 控制](#83-使用-rkavctl-控制)
  - [8.4 开机自启（systemd）](#84-开机自启systemd)
  - [8.5 关闭 daemon](#85-关闭-daemon)
- [9. 命令行参数](#9-命令行参数)
- [10. 实时指标说明](#10-实时指标说明)
- [11. C/C++ 混编关键设计](#11-cc-混编关键设计)
- [12. 故障排查](#12-故障排查)
- [13. 与 S3 的变更清单](#13-与-s3-的变更清单)
- [14. 后续演进路线](#14-后续演进路线)

---

## 1. 项目概述

**S3.1-rk-av-ipc-daemon-cpp** 是面向 Rockchip RK3568 平台的**音视频采集、硬件编码、AV 同步监测**服务化框架。

本项目是 S3（纯 C daemon）的 **C++ 重构版**，将控制面代码（Orchestrator、IPC Server、Pipeline 管理、客户端工具）用 **C++17** 重写，底层硬件驱动代码保持纯 C。

### 核心能力

| 能力 | 说明 |
|------|------|
| **V4L2 视频采集** | 支持 NV12/NV12M 多平面格式，MIPI CSI / USB Camera |
| **MPP 硬件编码** | H.264 硬编码，CBR 码率控制，支持自定义 fps/bitrate/gop |
| **ALSA 音频采集** | PCM S16LE，支持自定义采样率/声道数/chunk 大小 |
| **AV 同步监测** | 实时计算 A-V offset、drift、video/audio jitter (P50/P95) |
| **服务化架构** | daemon 常驻进程 + IPC 命令行控制，支持反复 start/stop |
| **C/C++ 混编** | C 底层驱动 + C++ 控制面，行业主流架构 |

### 技术栈

| 组件 | 技术 |
|------|------|
| 控制面语言 | **C++17** (`std::thread`, `std::mutex`, `std::atomic`, `std::string`) |
| 底层驱动语言 | **C11** (V4L2 ioctl, MPP API, ALSA snd_pcm_*) |
| 构建系统 | **CMake 3.16+**（替代 Makefile，支持 C/C++ 混编） |
| 交叉编译 | Buildroot aarch64-buildroot-linux-gnu-g++ |
| IPC 机制 | Unix Domain Socket (SOCK_STREAM) |

---

## 2. 版本演进

| 版本 | 代号 | 架构变化 | 语言 |
|------|------|---------|------|
| **S2** | 前代 | 一次性命令行程序 | 纯 C |
| **S3** | daemon 化 | daemon 常驻 + rkavctl 控制 | 纯 C |
| **S3.1** | **C++ 重构** | **控制面 C++ 重写 + CMake 构建** | **C + C++** |

### S3 → S3.1 关键变化

| 维度 | S3 | S3.1 (本项目) |
|------|-----|--------------|
| 控制面语言 | C (`pthread_mutex_t`, `snprintf`) | C++ (`std::mutex`, `std::string`, RAII) |
| 线程管理 | `pthread_create/join` | `std::thread` + `std::vector` |
| 状态机 | C struct + 函数 | C++ class `Orchestrator` |
| IPC 服务端 | C 函数 + 全局变量 | C++ class `IpcServer` |
| 客户端 | C (`char[]` 缓冲区) | C++ (`std::string`, `std::iostream`) |
| 原子操作 | C `<stdatomic.h>` | C++ `<atomic>` (头文件双模式兼容) |
| 构建系统 | Makefile | CMake + Toolchain 文件 |
| 底层驱动 | 纯 C | **不变，保持纯 C** |
| 文件后缀 | `.c` / `.h` | 控制面 `.cc` / `.h`，底层 `.c` / `.h` |

**底层库 (`lib/`, `include/rkav/`, `plugins/`) 完全不变，仅 `av_stats.h` 增加了 C++ 兼容层。**

---

## 3. C/C++ 分层架构

### 3.1 分层策略

```
┌─────────────────────────────────────────────────────┐
│                  C++ 控制面 (C++17)                   │
│                                                      │
│  ┌─────────────┐ ┌──────────┐ ┌──────────────────┐  │
│  │ Orchestrator │ │IpcServer │ �� Pipeline (管理层) │  │
│  │    (.cc)     │ │  (.cc)   │ │     (.cc)        │  │
│  └──────┬───────┘ └─────┬────┘ └────────┬─────────┘  │
│         │               │               │            │
│  ┌──────┴───────────────┴───────────────┴─────────┐  │
│  │              extern "C" 边界                     │  │
│  └──────┬───────────────┬───────────────┬─────────┘  │
│         │               │               │            │
│  ┌──────┴──────┐ ┌──────┴──────┐ ┌──────┴──────┐    │
│  │  V4L2 Cap   │ │  MPP Enc    │ │  ALSA Cap   │    │
│  │   (.c)      │ │   (.c)      │ │   (.c)      │    │
│  └─────────────┘ └─────────────┘ └─────────────┘    │
│                  C 底层驱动 (C11)                      ��
└───────────────────────���─────────────────────────────┘
```

| 层级 | 语言 | 理由 |
|------|------|------|
| `daemon/` — Orchestrator, IPC Server, Pipeline 管理 | **C++17** | 控制逻辑复杂，需要 RAII、类型安全、`std::thread` |
| `apps/rkavctl/` — 客户端工具 | **C++17** | 适合 `std::string`、异常处理 |
| `lib/` — V4L2, MPP, ALSA, BQueue, AvSync | **C11** | 直接调用内核/厂商 C API，保持高性能 |
| `include/rkav/` — 公共类型 | **C** (带 `extern "C"`) | POD 结构体，C/C++ 双向兼容 |
| `plugins/` — 输出插件 | **C11** | 纯 I/O 操作，保持简洁 |

### 3.2 整体架构图

```
                     用户终端
                        │
                  ┌─────┴─────┐
                  │  rkavctl   │  (C++ 命令行客户端)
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
                  │  │    IpcServer class  (C++ / .cc)       │  │
                  │  │  accept → parse → 调度 orch.xxx()     │  │
                  │  └──────────────┬───────────────────────┘  │
                  │                 │                           │
                  │  ┌──────────────┴──────���────────────────┐  │
                  │  │  Orchestrator class  (C++ / .cc)      │  │
                  │  │  Idle ←──→ Running ←──→ Stopping      │  │
                  │  │  std::mutex / std::atomic / RAII       │  │
                  │  └──────────────┬───────────────────────┘  │
                  │                 │                           │
                  │  ┌──────────────┴───────────────────────┐  │
                  │  │   Pipeline (C++ std::thread 管理)      │  │
                  │  │   内部调用 C 底层 API (extern "C")      │  │
                  │  │                                       │  │
                  │  │  ┌──────────┐    ┌──────────┐        │  │
                  │  │  │ V4L2 Cap │───→│ MPP Enc  │──┐     │  │
                  │  │  │  (C)     │    │  (C)     │  │     │  │
                  │  │  └──────────┘    └──────────┘  │     │  │
                  │  │       raw_vq(8)     h264_q(64) │     │  │
                  │  │                                │     │  │
                  │  │  ┌──────────┐           ┌──────┴──┐  │  │
                  │  │  │ ALSA Cap │           │ H264    │  │  │
                  │  │  │  (C)     │           │ Sink    │  │  │
                  │  │  └──────────┘           └─────────┘  │  │
                  │  │       aud_q(256)        ┌─────────┐  │  │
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

### 3.3 状态机

```
                  rkavctl start          rkavctl stop
         ┌───────────────────┐   ┌──────────────────────┐
         │                   ▼   │                       ▼
      ┌──────┐          ┌──────────┐            ┌───────────┐
      │ Idle │          │ Running  │            │ Stopping  │
      │      │◄─────────│          │◄───────────│           │
      └──────┘          └──────────┘            └───────────┘
         ▲                                           │
         └───────────────────────────────────────────┘
                    pipeline_join() 完毕
```

| 状态 | 对应枚举 | 说明 | 设备占用 |
|------|---------|------|---------|
| Idle | `OrchState::Idle` | daemon 启动后的初始状态 | 无 |
| Running | `OrchState::Running` | 6 个 pipeline 线程工作中 | V4L2 + ALSA + MPP |
| Stopping | `OrchState::Stopping` | 正在通知线程退出并 join | 释放中 |

### 3.4 线程模型

```
rkavd 进程
├── main thread          → signal handler + Orchestrator 初始化
├── IpcServer::run()     → accept 循环（串行处理所有命令）
│
│  以下 6 个线程仅在 Running 状态存在（std::thread）：
├── video_capture_thread → V4L2 dequeue → 写入 raw_vq
├── video_encode_thread  → raw_vq → MPP 编码 → 写入 h264_q
├── audio_capture_thread → ALSA read → 写入 aud_q
├── h264_sink_thread     → h264_q → 写文件 + avsync_on_video
├── pcm_sink_thread      → aud_q  → 写文件 + avsync_on_audio
└── stats_print_thread   → 每秒打印 fps/bitrate/queue/avsync
```

### 3.5 数据流

```
视频链路：
  /dev/video0 → V4L2 dqbuf → VideoFrame → [raw_vq] → MPP encode
    → EncodedPacket → [h264_q] → fwrite(output.h264) + avsync_on_video()

音频链路：
  ALSA hw:X,Y → snd_pcm_readi → AudioChunk → [aud_q]
    → fwrite(output.pcm) + avsync_on_audio()

统计线路：
  stats_print_thread → 每秒 atomic exchange → 打印 fps/bitrate/drops/queue/avsync
```

---

## 4. 目录结构

```
S3.1-rk-av-ipc-daemon-cpp/
│
├── CMakeLists.txt                            # CMake 构建（替代 Makefile）
├── cmake/
│   └── aarch64-rk3568.cmake                  # 交叉编译工具链文件
├── build.sh                                  # 一键构建脚本
├── README.md                                 # 本文档
│
├── daemon/                                   # ★ C++ 控制面
│   ├── rkavd_main.cc                         #   daemon 入口（信号处理 + IpcServer 启动）
│   ├── orchestrator.h                        #   Orchestrator 类定义（状态机）
│   ├── orchestrator.cc                       #   Orchestrator 实现（start/stop/status）
│   ├── pipeline.h                            #   pipeline_start/join 接口
│   ├── pipeline.cc                           #   6 个数据面线程（std::thread）
│   ├── ipc_server.h                          #   IpcServer 类定义
│   └── ipc_server.cc                         #   Unix socket 服务端实现
│
├── apps/                                     #
│   ├── app_config.h                          #   AppConfig 结构体（保持 C）
│   ├── app_config.c                          #   命令行参数解析（保持 C）
│   └── rkavctl/
│       └── main.cc                           #   ★ C++ 客户端
│
├── include/rkav/                             # 公共头文件（C + extern "C"）
│   ├── types.h                               #   VideoFrame / AudioChunk / EncodedPacket
│   ├── bqueue.h                              #   BQueue 阻塞队列接口
│   └── time.h                                #   rkav_now_monotonic_us()
│
├── lib/                                      # 底层硬件抽象库（保持纯 C）
│   ├── core/
│   │   ├── av_stats.h                        #   AvStats（C/C++ 双模式原子类型）
│   │   └── av_stats.c                        #   每秒统计打印
│   ├── media/
│   │   ├── video/
│   │   │   ├── v4l2_capture.h/.c             #   V4L2 采集（mmap 多平面）
│   │   │   └── encoder_mpp.h/.c              #   MPP H.264 硬编码
│   │   ├── audio/
│   │   │   └── audio_capture.h/.c            #   ALSA PCM S16LE 采集
│   │   ├── buffer/
│   │   │   └── bqueue.c                      #   BQueue 阻塞队列实现
│   │   └── sync/
│   │       ├── avsync.h                      #   AV 同步分析接口
│   │       └── avsync.c                      #   offset/drift/jitter 计算
│   └── utils/
│       ├── log.h                             #   LOGI/LOGW/LOGE 日志宏
│       ├── log.c                             #   日志实现（带时间戳）
│       └── time.c                            #   CLOCK_MONOTONIC 时间函数
│
└── plugins/                                  # 输出插件（保持纯 C）
    └── sink_file/
        ├── sink.h                            #   EncSink 接口
        └── sink.c                            #   文件落地实现
```

---

## 5. 模块详解

### 5.1 daemon/ — C++ 控制面

#### Orchestrator 类 (`orchestrator.h/.cc`)

状态机核心，管理 daemon 的生命周期。

| 方法 | 说明 |
|------|------|
| `init(argc, argv)` | 加载 AppConfig，初始化状态为 Idle |
| `start()` | Idle→Running：初始化队列/stats/avsync → `pipeline_start()` |
| `stop()` | Running→Stopping→Idle：设 stop → `bq_close` → `pipeline_join` → 销毁 |
| `status()` | 读取原子统计快照，返回 JSON 字符串 |
| `shouldStop()` | 线程安全检查 `std::atomic<bool>` |
| `requestStop()` | 线程安全设置停止标志 |
| 析构函数 | RAII：自动 stop pipeline（如果 Running） |

**S3 → S3.1 变化**：
- `pthread_mutex_t mu` → `std::mutex mu_` + `std::lock_guard`
- `atomic_store/load` (C) → `std::atomic` `.store()/.load()` (C++)
- `snprintf(resp, ...)` → `return std::string(...)` （无缓冲区溢出风险）

#### IpcServer 类 (`ipc_server.h/.cc`)

Unix Domain Socket 服务端，监听 `/tmp/rkavd.sock`。

| 方法 | 说明 |
|------|------|
| `run()` | 阻塞运行 accept 循环 |
| `requestStop()` | 静态方法，信号处理器调用 |
| `handleCommand()` | 解析命令 → 调用 `orch_.start()/stop()/status()` |

**S3 → S3.1 变化**：
- 全局变量 `g_ipc_stop` → 静态成员 `std::atomic<bool> stop_flag_`
- `char resp[512]` → `std::string`
- 析构函数自动 `close(fd)` + `unlink(sock_path)` (RAII)

#### Pipeline 管理 (`pipeline.h/.cc`)

管理 6 个数据面线程的创建和回收。

| 函数 | 说明 |
|------|------|
| `pipeline_start(Orchestrator&)` | 创建 6 个 `std::thread`，存入 `orch.pipeline_threads_` |
| `pipeline_join(Orchestrator&)` | `joinable()` 检查 + `join()` + `clear()` |

**S3 → S3.1 变化**：
- `pthread_create` × 6 → `emplace_back(func, std::ref(orch))` × 6
- `pthread_join` × 6 → range-based for + `join()`
- 线程函数签名：`void*(void*)` → `void(Orchestrator&)`

### 5.2 apps/ — C++ 客户端

#### rkavctl (`apps/rkavctl/main.cc`)

极简 Unix socket 客户端，`connect → write → read → cout`。

使用 `std::string` 和 `std::iostream`，不链接 MPP/ALSA 库。

#### app_config (`apps/app_config.h/.c`)

保持纯 C，通过 `extern "C"` 被 C++ 代码 include。

### 5.3 lib/ — C 底层硬件抽象库

**全部保持纯 C，不做任何改动**（除 `av_stats.h` 增加 C++ 兼容层）。

| 模块 | 文件 | 说明 |
|------|------|------|
| V4L2 采集 | `v4l2_capture.c` | 多平面 mmap，NV12/NV12M |
| MPP 编码 | `encoder_mpp.c` | Rockchip MPP H.264 硬编码 |
| ALSA 采集 | `audio_capture.c` | PCM S16LE，条件编译 |
| 阻塞队列 | `bqueue.c` | 有界阻塞队列，pthread mutex+cond |
| AV 同步 | `avsync.c` | offset、drift、jitter P50/P95 |
| 统计 | `av_stats.c` | 原子计数器，每秒 exchange 并打印 |
| 时间 | `time.c` | `CLOCK_MONOTONIC` 微秒时间戳 |
| 日志 | `log.c` | 带时间戳的 `LOGI/LOGW/LOGE` |

### 5.4 include/rkav/ — 公共数据结构

所有头文件均带 `extern "C"` 包裹，C/C++ 双向兼容。

| 头文件 | 定义内容 |
|--------|---------|
| `types.h` | `VideoFrame`, `AudioChunk`, `EncodedPacket` |
| `bqueue.h` | `BQueue` 结构体 + API |
| `time.h` | `rkav_now_monotonic_us()` |

### 5.5 plugins/ — 输出插件

| 插件 | 说明 |
|------|------|
| `sink_file` | 当前唯一实现：fopen → fwrite → fclose |
| `sink_pipe_ffmpeg` | 预留接口 |

---

## 6. IPC 协议规范

**传输层**：Unix Domain Socket（`SOCK_STREAM`），路径 `/tmp/rkavd.sock`

### 请求格式

```
<COMMAND>\n
```

| 命令 | 说明 |
|------|------|
| `start` | 启动 pipeline |
| `stop` | 停止 pipeline |
| `status` | 查询状态和实时指标 |

### 响应格式

```
<OK|ERR> <JSON>\n
```

### 响应示例

```json
// IDLE 状态
OK {"state":"IDLE"}

// 启动成功
OK {"state":"RUNNING"}

// 已在运行
ERR {"msg":"already running"}

// RUNNING 状态详情
OK {"state":"RUNNING","fps":30,"bitrate_kbps":1985,"drops":0,"queue_depth":{"raw_v":1,"h264":3,"audio":8},"video_pts_delta_us":33333,"audio_pts_delta_us":20000,"av_offset_ms":1.20}

// 停止成功
OK {"state":"IDLE"}
```

---

## 7. 编译

### 7.1 前置依赖

| 依赖 | 用途 | 来源 |
|------|------|------|
| `aarch64-buildroot-linux-gnu-g++` | C++ 交叉编译器 | Rockchip SDK Buildroot |
| `aarch64-buildroot-linux-gnu-gcc` | C 交叉编��器 | Rockchip SDK Buildroot |
| `cmake` ≥ 3.16 | 构建系统 | `apt install cmake` |
| `libpthread` | 多线程 | glibc (sysroot) |
| `libasound` (ALSA) | 音频采集 | sysroot |
| `librockchip_mpp` | MPP 硬件编码 | sysroot / Rockchip SDK |
| `librt` | POSIX timer | glibc (sysroot) |
| `libstdc++` | C++ 标准库 | Buildroot toolchain |

### 7.2 交叉编译（在 PC 上编译，部署到板子）

```bash
# 进入项目目录
cd S3.1-rk-av-ipc-daemon-cpp

# 创建 build 目录并配置（只需执行一次）
mkdir -p build && cd build
cmake .. -DCMAKE_TOOLCHAIN_FILE=../cmake/aarch64-rk3568.cmake

# 编译
make -j$(nproc)
```

日常开发（改代码后重新编译）：

```bash
cd build
make -j$(nproc)
# cmake 自动检测改动，无需重新 cmake
```

或使用一键构建脚本：

```bash
chmod +x build.sh
./build.sh
```

### 7.3 本机编译（语法检查）

```bash
# 不指定 TOOLCHAIN_FILE，用本机 gcc/g++
mkdir -p build_host && cd build_host
cmake ..
make -j$(nproc)
# 生成 x86 二进制，不能在板子上运行，但可验证编译正确性
```

### 7.4 编译产物

```bash
$ ls -lh build/
├── rkavd           # daemon 可执行文件 (aarch64, 链接 mpp/alsa/pthread/stdc++)
├── rkavctl         # 客户端可执行文件 (aarch64, 仅链接 pthread)
└── librkav_lib.a   # C 底层静态库

# 确认目标架构
$ file build/rkavd
# ELF 64-bit LSB executable, ARM aarch64 ...
```

### 7.5 清理与重建

```bash
# 清理编译产物
cd build && make clean

# 完全重建
cd .. && rm -rf build
mkdir build && cd build
cmake .. -DCMAKE_TOOLCHAIN_FILE=../cmake/aarch64-rk3568.cmake
make -j$(nproc)
```

### 常用 cmake 参数

| 场景 | 命令 |
|------|------|
| 交叉编译 | `cmake .. -DCMAKE_TOOLCHAIN_FILE=../cmake/aarch64-rk3568.cmake` |
| Debug 模式 | `cmake .. -DCMAKE_BUILD_TYPE=Debug` |
| Release 优化 | `cmake .. -DCMAKE_BUILD_TYPE=Release` |
| 查看详细命令 | `make VERBOSE=1` |
| 指定 FFmpeg 路径 | `cmake .. -DFFMPEG_PREFIX=/path/to/ffmpeg` |

---

## 8. 部署与运行

### 8.1 部署到开发板

```bash
# scp 拷贝
scp build/rkavd build/rkavctl root@<板子IP>:/usr/local/bin/

# 给执行权限
ssh root@<板子IP> "chmod +x /usr/local/bin/rkavd /usr/local/bin/rkavctl"
```

### 8.2 启动 daemon

```bash
# 基本启动（使用默认参数）
rkavd &

# 指定参数启��
rkavd --video-dev /dev/video0 --size 1280x720 --fps 30 --bitrate 2000000 --audio-dev hw:1,0 &

# 启动后输出：
# [INFO] ========================================
# [INFO]   rkavd (S4-C++) starting...
# [INFO] ========================================
# [INFO] [CFG] video: dev=/dev/video0 size=1280x720 fps=30 ...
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

# 查看实时指标
$ rkavctl status
OK {"state":"RUNNING","fps":30,"bitrate_kbps":1985,"drops":0,...}

# 停止采集
$ rkavctl stop
OK {"state":"IDLE"}

# 可以反复 start/stop，不需要重启 daemon
```

### 8.4 开机自启（systemd）

```bash
cat > /etc/systemd/system/rkavd.service << 'EOF'
[Unit]
Description=RK AV IPC Daemon (S3.1 C++)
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

# 查看日志
journalctl -u rkavd -f
```

### 8.5 关闭 daemon

```bash
# 方式 1：Ctrl+C（前台运行时）

# 方式 2：发信号
kill $(pidof rkavd)

# 方式 3：systemd
systemctl stop rkavd
```

daemon 收到 SIGINT/SIGTERM 后：
1. `IpcServer::requestStop()` → 退出 accept 循环
2. `Orchestrator` 析构 → 如果 Running 则自动 stop pipeline
3. 所有 `std::thread` join 完毕 → 释放设备
4. 清理 `/tmp/rkavd.sock` → 正常退出

---

## 9. 命令行参数

### rkavd 参数

| 参数 | 默认值 | 说明 |
|------|--------|------|
| `--video-dev <path>` | `/dev/video0` | V4L2 设备节点 |
| `--size <WxH>` | `1280x720` | 采集分辨率 |
| `--fps <n>` | `30` | 视频帧率 |
| `--bitrate <bps>` | `2000000` | 编码码率 (bits/sec) |
| `--audio-dev <name>` | `hw:0,0` | ALSA 设备名 |
| `--sample-rate <hz>` | `48000` | 音频采样率 |
| `--channels <n>` | `2` | 音频声道数 |
| `--out-h264 <path>` | `output.h264` | H.264 输出文件路径 |
| `--out-pcm <path>` | `output.pcm` | PCM 输出文件路径 |
| `--sec <n>` | `0` (无限) | 自动停止秒数 |

### rkavctl 命令

```
Usage: rkavctl <start|stop|status>
```

---

## 10. 实时指标说明

`rkavctl status` 在 Running 状态下返回的 JSON 字段：

| 字段 | 类型 | 单位 | 说明 |
|------|------|------|------|
| `state` | string | — | `"IDLE"` 或 `"RUNNING"` |
| `fps` | int | frames/sec | 当前秒视频编码帧数 |
| `bitrate_kbps` | int | kbps | 当前秒编码输出码率 |
| `drops` | int | count | 当前秒丢帧数 |
| `queue_depth.raw_v` | int | count | 原始视频帧队列占用 |
| `queue_depth.h264` | int | count | 编码后队列占用 |
| `queue_depth.audio` | int | count | 音频队列占用 |
| `video_pts_delta_us` | int | μs | 视频帧 PTS 间隔 |
| `audio_pts_delta_us` | int | μs | 音频 chunk PTS 间隔 |
| `av_offset_ms` | float | ms | 音视频 PTS 偏移 |

daemon 日志（每秒一次）：

| 日志标签 | 内容 |
|---------|------|
| `[STAT]` | `video_fps` / `enc_bitrate` / `audio_chunks_per_sec` / `drop_count` |
| `[Q]` | 三个队列的 `size/capacity` |
| `[AVSYNC]` | `av_offset_ms` / `drift_msps` / `v_jitter P50/P95` / `a_jitter P50/P95` |

---

## 11. C/C++ 混编关键设计

### `av_stats.h` 双模式原子类型

`av_stats.h` 是唯一需要同时被 C 和 C++ include 的含原子类型的头文件。使用 `#ifdef __cplusplus` 分支：

- **C 模式**：`#include <stdatomic.h>` → `atomic_uint_fast64_t`
- **C++ 模式**：`#include <atomic>` → `std::atomic<uint64_t>`

两者在 aarch64 上 ABI 兼容（都是 8 字节对齐的 uint64_t），因此 C 编译的 `av_stats.c` 和 C++ 编译的 `orchestrator.cc` 可以操作同一个 `AvStats` 实例。

### extern "C" 边界

所有 C 头文件均已内置 `extern "C"` 保护：

```c
#ifdef __cplusplus
extern "C" {
#endif
// ... C 声明 ...
#ifdef __cplusplus
}
#endif
```

C++ 文件 include C 头时，额外用 `extern "C" {}` 包裹以确保链接符号正确：

```cpp
extern "C" {
#include "lib/media/video/v4l2_capture.h"
#include "lib/core/av_stats.h"
}
```

### void* 隐式转换

C 允许 `void*` 隐式转换到任意指针，C++ 不允许。所有 `malloc/calloc` 调用均使用 `static_cast`：

```cpp
auto *vf = static_cast<VideoFrame *>(calloc(1, sizeof(VideoFrame)));
```

### 队列容量选择

| 队列 | 容量 | 理由 |
|------|------|------|
| `raw_vq` | 8 | 原始帧很大（~1.3MB），小容量控内存 |
| `h264_q` | 64 | 编码后帧很小，大容量吸收突发 |
| `aud_q` | 256 | 音频 chunk 极小，大容量防 xrun |

---

## 12. 故障排查

### rkavctl 连接失败

```bash
$ rkavctl status
Failed to connect to rkavd. Is it running?

# 排查：
ps aux | grep rkavd         # daemon 是否在跑
ls -la /tmp/rkavd.sock      # socket 文件是否存在
rm -f /tmp/rkavd.sock       # 清理残留后重启
```

### 视频设备打开失败

```bash
ls /dev/video*               # 确认设备节点
fuser /dev/video0            # 确认没被占用
dmesg | grep -i "rkisp\|video\|csi"  # 确认驱动加载
```

### 编译错误：_Atomic 不是类型名

**原因**：C 的 `<stdatomic.h>` 被 C++ 编译器 include。
**解决**：确保 `av_stats.h` 使用了 `#ifdef __cplusplus` 双模式（见上文分层设计）。

### 链接错误：undefined reference to C 函数

**原因**：C++ 编译器按 C++ name mangling 查找符号。
**解决**：确保 include C 头文件时有 `extern "C"` 包裹。

### Debug 编译

```bash
cd build
cmake .. -DCMAKE_TOOLCHAIN_FILE=../cmake/aarch64-rk3568.cmake -DCMAKE_BUILD_TYPE=Debug
make -j$(nproc)

# 在板子上用 gdbserver
gdbserver :1234 /usr/local/bin/rkavd

# 在 PC 上用 gdb
aarch64-buildroot-linux-gnu-gdb build/rkavd
(gdb) target remote <板子IP>:1234
```

---

## 13. 与 S3 的变更清单

| # | 操作 | S3 文件 | S3.1 文件 | 说明 |
|---|------|---------|-----------|------|
| 1 | 重写 | `daemon/rkavd_main.c` | `daemon/rkavd_main.cc` | C++ 入口 |
| 2 | 重写 | `daemon/orchestrator.h/.c` | `daemon/orchestrator.h/.cc` | struct → class |
| 3 | 重写 | `daemon/pipeline.h/.c` | `daemon/pipeline.h/.cc` | pthread → std::thread |
| 4 | 重写 | `daemon/ipc_server.h/.c` | `daemon/ipc_server.h/.cc` | 函数 → class |
| 5 | 重写 | `apps/rkavctl/main.c` | `apps/rkavctl/main.cc` | C++ iostream |
| 6 | 删除 | `apps/rkavctl/ipc_client.h/.c` | — | 内联到 main.cc |
| 7 | 修改 | `lib/core/av_stats.h` | `lib/core/av_stats.h` | 增加 `#ifdef __cplusplus` 双模式 |
| 8 | 不变 | `lib/**` 其余全部 | 同路径 | 0 行改动 |
| 9 | 不变 | `include/rkav/**` | 同路径 | 0 行改动 |
| 10 | 不变 | `plugins/**` | 同路径 | 0 行改动 |
| 11 | 不变 | `apps/app_config.h/.c` | 同路径 | 0 行改动 |
| 12 | 替换 | `Makefile` | `CMakeLists.txt` + `cmake/` | CMake 构建 |
| 13 | 新增 | — | `build.sh` | 一键构建脚本 |

---

## 14. 后续演进路线

| 阶段 | 目标 | 说明 |
|------|------|------|
| **S4** | 多路订阅 | 多个客户端 connect，独立 subscribe 视频/音频/stats |
| **S5** | RTMP/推流 | `ENC_SINK_PIPE_FFMPEG`，`rkavctl start --sink rtmp://...` |
| **S6** | 动态配置 | 运行时修改 bitrate/fps/分辨率，不需要 stop |
| **S7** | Web 控制台 | HTTP API + 简单网页，查看实时预览和统计图表 |
| **S8** | 多路输入 | 多 camera + 多路音频，独立 pipeline 管理 |

---

## License

MIT