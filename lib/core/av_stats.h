#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C"{
#endif

/*
 * C11 <stdatomic.h> 无法在 C++ 下直接使用（_Atomic 关键字不被识别）。
 * 这里改用 GCC/Clang 的 __atomic 内建，确保 C/C++ 都可编译。
 */
static inline uint64_t rkav_atomic_load_u64(const uint64_t *p) {
    return __atomic_load_n(p, __ATOMIC_RELAXED);
}
static inline void rkav_atomic_store_u64(uint64_t *p, uint64_t v) {
    __atomic_store_n(p, v, __ATOMIC_RELAXED);
}
static inline uint64_t rkav_atomic_exchange_u64(uint64_t *p, uint64_t v) {
    return __atomic_exchange_n(p, v, __ATOMIC_RELAXED);
}
static inline uint64_t rkav_atomic_fetch_add_u64(uint64_t *p, uint64_t v) {
    return __atomic_fetch_add(p, v, __ATOMIC_RELAXED);
}

typedef struct {
    uint64_t video_frames;   // per 1s
    uint64_t enc_bytes;      // per 1s
    uint64_t audio_chunks;   // per 1s
    uint64_t drop_count;     // per 1s
} AvStats;

void av_stats_init(AvStats *stats);
void av_stats_tick_print(AvStats *s);

static inline void av_stats_inc_video_frame(AvStats *s) {
    rkav_atomic_fetch_add_u64(&s->video_frames, 1);
}
static inline void av_stats_add_enc_bytes(AvStats *s, uint64_t bytes) {
    rkav_atomic_fetch_add_u64(&s->enc_bytes, bytes);
}
static inline void av_stats_inc_audio_chunk(AvStats *s) {
    rkav_atomic_fetch_add_u64(&s->audio_chunks, 1);
}
static inline void av_stats_add_drop(AvStats *s, uint64_t n) {
    rkav_atomic_fetch_add_u64(&s->drop_count, n);
}


#ifdef __cplusplus
}
#endif