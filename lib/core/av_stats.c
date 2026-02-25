#include "av_stats.h"
#include "lib/utils/log.h"


void av_stats_init(AvStats *s)
{
    if (!s) return;
    rkav_atomic_store_u64(&s->video_frames, 0);
    rkav_atomic_store_u64(&s->enc_bytes, 0);
    rkav_atomic_store_u64(&s->audio_chunks, 0);
    rkav_atomic_store_u64(&s->drop_count, 0);
}

void av_stats_tick_print(AvStats *s)
{
    if(!s) return;

    uint64_t frames = rkav_atomic_exchange_u64(&s->video_frames, 0);
    uint64_t bytes  = rkav_atomic_exchange_u64(&s->enc_bytes, 0);
    uint64_t achk   = rkav_atomic_exchange_u64(&s->audio_chunks, 0);
    uint64_t drops  = rkav_atomic_exchange_u64(&s->drop_count, 0);

    uint64_t kbps = (bytes * 8) / 1000; // convert to kbps

    LOGI("[STAT] video_fps=%llu enc_bitrate=%llukbps audio_chunks_per_sec=%llu drop_count=%llu",
         (unsigned long long)frames,
         (unsigned long long)kbps,
         (unsigned long long)achk,
         (unsigned long long)drops);
}