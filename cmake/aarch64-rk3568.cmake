# 告诉 CMake 目标是 Linux aarch64
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

# SDK 路径
set(SDK_OUT "$ENV{HOME}/rk3568_linux_sdk/buildroot/output/rockchip_atk_dlrk3568")
set(CROSS_PREFIX "${SDK_OUT}/host/bin/aarch64-buildroot-linux-gnu-")

# 编译器
set(CMAKE_C_COMPILER   "${CROSS_PREFIX}gcc")
set(CMAKE_CXX_COMPILER "${CROSS_PREFIX}g++")

# sysroot
set(CMAKE_SYSROOT "${SDK_OUT}/host/aarch64-buildroot-linux-gnu/sysroot")

# 库搜索路径
set(CMAKE_FIND_ROOT_PATH "${CMAKE_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)

# 链接目录（sysroot 下的 MPP 库路径）
link_directories(
    ${CMAKE_SYSROOT}/usr/lib
    ${CMAKE_SYSROOT}/usr/lib/rockchip
)