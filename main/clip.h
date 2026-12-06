#pragma once

// Loop clip (.dcv) produced by tools/pack_clip.py and memory-mapped from
// the "clip" flash partition.

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    uint16_t width;
    uint16_t height;
    uint16_t fps;
    uint32_t frame_count;
    const uint32_t *frame_offsets;  // frame_count + 1 entries, from base
    const uint8_t *base;
    // Interleaved s16 PCM; NULL when the clip has no audio
    const int16_t *audio;
    uint16_t audio_channels;
    uint32_t audio_rate;
    uint32_t audio_length;          // samples per channel
} clip_t;

esp_err_t clip_open(const char *partition_label, clip_t *clip);

static inline const uint8_t *clip_frame(const clip_t *clip, uint32_t index, size_t *size)
{
    uint32_t begin = clip->frame_offsets[index];
    *size = clip->frame_offsets[index + 1] - begin;
    return clip->base + begin;
}
