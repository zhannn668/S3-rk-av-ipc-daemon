cmake_minimum_required(VERSION 3.16)
project(S4-rk-av-ipc-daemon LANGUAGES C CXX)

set(CMAKE_C_STANDARD   11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ==== SDK 路径 ====
set(FFMPEG_PREFIX "$ENV{HOME}/ffmpeg_rk3568/install/usr" CACHE PATH "FFmpeg install prefix")

# ==== 公共 include ====
include_directories(
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/apps
    ${CMAKE_SOURCE_DIR}/lib/core
    ${CMAKE_SOURCE_DIR}/lib/media/audio
    ${CMAKE_SOURCE_DIR}/lib/media/video
    ${CMAKE_SOURCE_DIR}/plugins/sink_file
    ${CMAKE_SOURCE_DIR}/include
    ${FFMPEG_PREFIX}/include
)

# ==== 编译宏 ====
add_compile_definitions(
    _POSIX_C_SOURCE=200809L
    _XOPEN_SOURCE=700
    _GNU_SOURCE
)

# ==== 底层 C 静态库 ====
add_library(rkav_lib STATIC
    lib/utils/log.c
    lib/utils/time.c
    lib/media/video/v4l2_capture.c
    lib/media/video/encoder_mpp.c
    lib/media/audio/audio_capture.c
    lib/media/buffer/bqueue.c
    lib/media/sync/avsync.c
    lib/core/av_stats.c
    plugins/sink_file/sink.c
    apps/app_config.c
)
# 这个库只用 C 编译器
set_target_properties(rkav_lib PROPERTIES LINKER_LANGUAGE C)

# ==== rkavd 守护进程（C++） ====
add_executable(rkavd
    daemon/rkavd_main.cc
    daemon/orchestrator.cc
    daemon/ipc_server.cc
    daemon/pipeline.cc
)
target_link_libraries(rkavd PRIVATE
    rkav_lib
    pthread
    asound
    rockchip_mpp
    rt
)

# ==== rkavctl 客户端（C++） ====
add_executable(rkavctl
    apps/rkavctl/main.cc
    lib/utils/log.c
    lib/utils/time.c
)
target_link_libraries(rkavctl PRIVATE pthread)

# ==== 安装 ====
install(TARGETS rkavd rkavctl DESTINATION /usr/local/bin)