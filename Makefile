# ==== Toolchain & paths (优先使用 Buildroot environment-setup 导出的变量) ====

SDK_OUT        ?= $(HOME)/rk3568_linux_sdk/buildroot/output/rockchip_atk_dlrk3568
DEFAULT_SYSROOT := $(SDK_OUT)/host/aarch64-buildroot-linux-gnu/sysroot

# sysroot：优先 SYSROOT，其次 SDKTARGETSYSROOT，最后默认
SYSROOT ?= $(if $(SDKTARGETSYSROOT),$(SDKTARGETSYSROOT),$(DEFAULT_SYSROOT))

# 交叉编译器前缀
CROSS_PREFIX ?= $(SDK_OUT)/host/bin/aarch64-buildroot-linux-gnu-

# 如果 CC 还是 make 的默认值(cc)，就强制换成交叉编译器
ifeq ($(origin CC),default)
CC := $(CROSS_PREFIX)gcc
endif

# 顺手把常用工具也补上（可选但推荐）
ifeq ($(origin AR),default)
AR := $(CROSS_PREFIX)ar
endif
ifeq ($(origin STRIP),default)
STRIP := $(CROSS_PREFIX)strip
endif

# （预留）FFMPEG & MPP 安装前缀
FFMPEG_PREFIX ?= /home/zhan/ffmpeg_rk3568/install/usr

# ==== Includes ====
CFLAGS  := --sysroot=$(SYSROOT)
CFLAGS  += -D_POSIX_C_SOURCE=200809L
CFLAGS  += -D_XOPEN_SOURCE=700
CFLAGS  += -I$(SYSROOT)/usr/include
CFLAGS  += -I$(SYSROOT)/usr/include/rockchip
CFLAGS  += -I$(FFMPEG_PREFIX)/include
CFLAGS  += -I.
CFLAGS  += -I./apps
CFLAGS  += -I./lib/core
CFLAGS  += -I./lib/media/audio
CFLAGS  += -I./lib/media/video
CFLAGS  += -I./plugins/sink_file
CFLAGS  += -I./include
CFLAGS  += -D_GNU_SOURCE
CFLAGS  += -O2 -Wall -Wextra -std=gnu11



# ==== Libs ====
LDFLAGS := --sysroot=$(SYSROOT)
LDFLAGS += -L$(SYSROOT)/usr/lib
LDFLAGS += -L$(SYSROOT)/usr/lib/rockchip
LDFLAGS += -L$(FFMPEG_PREFIX)/lib

# 线程/ALSA/MPP
LIBS    := -lpthread -lasound -lrockchip_mpp -lrt
# 如果你的系统是 -lmpp：make MPP_LIB=-lmpp
# MPP_LIB ?= -lrockchip_mpp


# ==== Sources ====
SRCS_COMMON := \
    lib/utils/log.c \
    lib/utils/time.c

SRCS_DAEMON := \
    $(SRCS_COMMON) \
    lib/media/video/v4l2_capture.c \
    lib/media/video/encoder_mpp.c \
    lib/media/audio/audio_capture.c \
    plugins/sink_file/sink.c \
    apps/app_config.c \
    lib/core/av_stats.c \
    lib/media/buffer/bqueue.c \
    lib/media/sync/avsync.c \
    daemon/orchestrator.c  \
    daemon/ipc_server.c  \
    daemon/pipeline.c  \
    daemon/rkavd_main.c

SRCS_CLIENT := \
    $(SRCS_COMMON) \
    apps/rkavctl/ipc_client.c  \
    apps/rkavctl/main.c

OBJS_DAEMON := $(SRCS_DAEMON:.c=.o)
OBJS_CLIENT := $(SRCS_CLIENT:.c=.o)

# Targets
TARGET_DAEMON := bin/rkavd
TARGET_CLIENT := bin/rkavctl

# ==== Rules ====
.PHONY: all clean

all: $(TARGET_DAEMON) $(TARGET_CLIENT)

$(TARGET_DAEMON): $(OBJS_DAEMON)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $^ -o $@ $(LDFLAGS) $(LIBS)

$(TARGET_CLIENT): $(OBJS_CLIENT)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $^ -o $@ $(LDFLAGS) $(LIBS)

src/%.o: src/%.c
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(OBJS_DAEMON) $(OBJS_CLIENT) $(TARGET_DAEMON) $(TARGET_CLIENT)
