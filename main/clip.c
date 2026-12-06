#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "clip.h"
#include "clip_stream.h"

static const char *TAG = "clip";

// File header; see tools/pack_clip.py
typedef struct __attribute__((packed)) {
    char magic[4];
    uint16_t width;
    uint16_t height;
    uint16_t fps;
    uint16_t audio_channels;
    uint32_t audio_rate;
    uint32_t frame_count;
    uint32_t audio_offset;
    uint32_t audio_size;
    uint32_t reserved;
} clip_header_t;

// Checks the header against the size of what holds the clip and fills in
// the format fields of the clip.
static esp_err_t parse_header(const clip_header_t *hdr, size_t source_size, clip_t *clip)
{
    ESP_RETURN_ON_FALSE(memcmp(hdr->magic, "DCV1", 4) == 0, ESP_ERR_INVALID_VERSION, TAG,
                        "not a clip");
    ESP_RETURN_ON_FALSE(hdr->width && hdr->height && hdr->fps && hdr->frame_count,
                        ESP_ERR_INVALID_SIZE, TAG, "bad clip format");
    uint64_t table_end = sizeof(*hdr) + 4ull * (hdr->frame_count + 1);
    uint64_t size = (uint64_t)hdr->audio_offset + hdr->audio_size;
    ESP_RETURN_ON_FALSE(table_end <= hdr->audio_offset && size <= source_size,
                        ESP_ERR_INVALID_SIZE, TAG, "clip is truncated");

    *clip = (clip_t) {
        .width = hdr->width,
        .height = hdr->height,
        .fps = hdr->fps,
        .frame_count = hdr->frame_count,
        .audio_offset = hdr->audio_offset,
    };
    if (hdr->audio_channels && hdr->audio_size >= 2u * hdr->audio_channels) {
        clip->audio_channels = hdr->audio_channels;
        clip->audio_rate = hdr->audio_rate;
        clip->audio_length = hdr->audio_size / (2 * hdr->audio_channels);
    }
    return ESP_OK;
}

static esp_err_t check_offsets(const clip_t *clip)
{
    const uint32_t *off = clip->frame_offsets;
    uint32_t table_end = sizeof(clip_header_t) + 4 * (clip->frame_count + 1);
    for (uint32_t i = 0; i < clip->frame_count; i++) {
        ESP_RETURN_ON_FALSE(off[i] >= table_end && off[i] < off[i + 1] &&
                            off[i + 1] <= clip->audio_offset, ESP_ERR_INVALID_SIZE,
                            TAG, "bad offset for frame %lu", i);
    }
    return ESP_OK;
}

static void log_clip(const clip_t *clip, const char *source)
{
    ESP_LOGI(TAG, "%s: %ux%u @ %u fps, %lu frames, audio %u ch %lu Hz %lu samples", source,
             clip->width, clip->height, clip->fps, clip->frame_count,
             clip->audio_channels, clip->audio_rate, clip->audio_length);
}

esp_err_t clip_open_partition(const char *partition_label, clip_t *clip)
{
    const esp_partition_t *part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, partition_label);
    ESP_RETURN_ON_FALSE(part, ESP_ERR_NOT_FOUND, TAG, "partition '%s' not found", partition_label);

    clip_header_t hdr;
    ESP_RETURN_ON_ERROR(esp_partition_read(part, 0, &hdr, sizeof(hdr)), TAG, "header read failed");
    ESP_RETURN_ON_ERROR(parse_header(&hdr, part->size, clip), TAG,
                        "no clip in partition '%s'", partition_label);

    const void *map;
    esp_partition_mmap_handle_t handle;
    size_t size = hdr.audio_offset + hdr.audio_size;
    ESP_RETURN_ON_ERROR(esp_partition_mmap(part, 0, size, ESP_PARTITION_MMAP_DATA, &map, &handle),
                        TAG, "mmap failed");
    clip->base = map;
    clip->frame_offsets = (const uint32_t *)(clip->base + sizeof(hdr));
    esp_err_t err = check_offsets(clip);
    if (err != ESP_OK) {
        esp_partition_munmap(handle);
        return err;
    }
    log_clip(clip, partition_label);
    return ESP_OK;
}

esp_err_t clip_open_file(const char *path, clip_t *clip)
{
    int fd = open(path, O_RDONLY);
    ESP_RETURN_ON_FALSE(fd >= 0, ESP_ERR_NOT_FOUND, TAG, "%s not found", path);

    esp_err_t ret = ESP_OK;
    uint32_t *offsets = NULL;
    struct stat st;
    clip_header_t hdr;
    ESP_GOTO_ON_FALSE(fstat(fd, &st) == 0 && read(fd, &hdr, sizeof(hdr)) == sizeof(hdr),
                      ESP_ERR_INVALID_SIZE, fail, TAG, "header read failed");
    ESP_GOTO_ON_ERROR(parse_header(&hdr, st.st_size, clip), fail, TAG, "%s is no clip", path);

    // The offset table stays in RAM: 4 bytes per frame (58 KB for 10 min)
    size_t table_size = 4 * (clip->frame_count + 1);
    offsets = heap_caps_malloc_prefer(table_size, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    ESP_GOTO_ON_FALSE(offsets, ESP_ERR_NO_MEM, fail, TAG, "no memory for the offset table");
    ESP_GOTO_ON_FALSE(read(fd, offsets, table_size) == (ssize_t)table_size, ESP_ERR_INVALID_SIZE,
                      fail, TAG, "offset table read failed");
    clip->frame_offsets = offsets;
    ESP_GOTO_ON_ERROR(check_offsets(clip), fail, TAG, "bad offset table");
    close(fd);
    fd = -1;

    ESP_GOTO_ON_ERROR(clip_stream_start(clip, path), fail, TAG, "streaming failed to start");
    log_clip(clip, path);
    return ESP_OK;

fail:
    if (fd >= 0) {
        close(fd);
    }
    free(offsets);
    clip->frame_offsets = NULL;
    return ret;
}

const uint8_t *clip_frame_acquire(const clip_t *clip, int64_t frame, size_t *size)
{
    if (clip->stream) {
        return clip_stream_frame_acquire(clip, frame, size);
    }
    uint32_t index = frame % clip->frame_count;
    uint32_t begin = clip->frame_offsets[index];
    *size = clip->frame_offsets[index + 1] - begin;
    return clip->base + begin;
}

void clip_frame_release(const clip_t *clip)
{
    if (clip->stream) {
        clip_stream_frame_release(clip);
    }
}

const int16_t *clip_audio_acquire(const clip_t *clip, int64_t sample, uint32_t *count)
{
    if (clip->stream) {
        return clip_stream_audio_acquire(clip, sample, count);
    }
    uint32_t pos = sample % clip->audio_length;
    *count = clip->audio_length - pos;
    return (const int16_t *)(clip->base + clip->audio_offset) + (size_t)pos * clip->audio_channels;
}

void clip_audio_release(const clip_t *clip)
{
    if (clip->stream) {
        clip_stream_audio_release(clip);
    }
}
