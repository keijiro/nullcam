#pragma once

// Streams a clip file into read-ahead buffers (used by clip.c).

#include "clip.h"

// Opens the file a second time for the reader and starts the reader task.
// The format fields and offset table of the clip must be filled in.
esp_err_t clip_stream_start(clip_t *clip, const char *path);

const uint8_t *clip_stream_frame_acquire(const clip_t *clip, int64_t frame, size_t *size);
void clip_stream_frame_release(const clip_t *clip);
const int16_t *clip_stream_audio_acquire(const clip_t *clip, int64_t sample, uint32_t *count);
void clip_stream_audio_release(const clip_t *clip);
