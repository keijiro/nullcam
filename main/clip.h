#pragma once

// Loop clip (.dcv) produced by tools/pack_clip.py.
//
// A clip comes either from the "clip" flash partition, memory-mapped as a
// whole, or from a file on the SD card, streamed into read-ahead buffers
// (clip_stream.c). Either way the video and audio tasks get at the data
// through the acquire/release calls below, by absolute position: frame
// number or sample number counted from boot on the shared clock, which
// the clip repeats from.

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct clip_stream clip_stream_t;

typedef struct {
    uint16_t width;
    uint16_t height;
    uint16_t fps;
    uint32_t frame_count;
    const uint32_t *frame_offsets;  // frame_count + 1 entries, from the file start
    uint16_t audio_channels;        // 0 when the clip has no audio
    uint32_t audio_rate;
    uint32_t audio_offset;          // interleaved s16 PCM, from the file start
    uint32_t audio_length;          // samples per channel
    // Still for the LCD (NULL when the clip has none): RGB565 pixels,
    // little-endian, row by row. See clip_thumbnail_release().
    const uint8_t *thumbnail;
    uint16_t thumbnail_width;
    uint16_t thumbnail_height;
    // Exactly one of these is set
    const uint8_t *base;            // the mapped flash partition
    clip_stream_t *stream;          // the file being streamed
} clip_t;

// Opens a clip in a flash partition.
esp_err_t clip_open_partition(const char *partition_label, clip_t *clip);

// Opens a clip file and starts streaming it, following the clock.
esp_err_t clip_open_file(const char *path, clip_t *clip);

// Frees the thumbnail when it was loaded into RAM (clips on the SD card)
// and clears clip->thumbnail.
void clip_thumbnail_release(clip_t *clip);

// Returns the JPEG of the given frame, or NULL when it is not loaded (yet).
// A non-NULL frame stays valid until clip_frame_release(). Only one frame
// may be held at a time.
const uint8_t *clip_frame_acquire(const clip_t *clip, int64_t frame, size_t *size);
void clip_frame_release(const clip_t *clip);

// Returns the interleaved samples from the given position on and how many
// of them (per channel) are contiguous there. NULL means that many samples
// are not loaded. Same holding rule as for frames.
const int16_t *clip_audio_acquire(const clip_t *clip, int64_t sample, uint32_t *count);
void clip_audio_release(const clip_t *clip);
