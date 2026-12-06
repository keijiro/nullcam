#include <string.h>
#include "esp_check.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "clip.h"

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

esp_err_t clip_open(const char *partition_label, clip_t *clip)
{
    const esp_partition_t *part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, partition_label);
    ESP_RETURN_ON_FALSE(part, ESP_ERR_NOT_FOUND, TAG, "partition '%s' not found", partition_label);

    clip_header_t hdr;
    ESP_RETURN_ON_ERROR(esp_partition_read(part, 0, &hdr, sizeof(hdr)), TAG, "header read failed");
    ESP_RETURN_ON_FALSE(memcmp(hdr.magic, "DCV1", 4) == 0, ESP_ERR_INVALID_VERSION, TAG,
                        "no clip in partition '%s'", partition_label);
    ESP_RETURN_ON_FALSE(hdr.width && hdr.height && hdr.fps && hdr.frame_count, ESP_ERR_INVALID_SIZE,
                        TAG, "bad clip format");

    uint32_t size = hdr.audio_offset + hdr.audio_size;
    uint32_t table_end = sizeof(hdr) + 4 * (hdr.frame_count + 1);
    ESP_RETURN_ON_FALSE(table_end <= hdr.audio_offset && size <= part->size, ESP_ERR_INVALID_SIZE,
                        TAG, "clip does not fit the partition");

    const void *map;
    esp_partition_mmap_handle_t handle;
    ESP_RETURN_ON_ERROR(esp_partition_mmap(part, 0, size, ESP_PARTITION_MMAP_DATA, &map, &handle),
                        TAG, "mmap failed");

    const uint8_t *base = map;
    const uint32_t *offsets = (const uint32_t *)(base + sizeof(hdr));
    for (uint32_t i = 0; i < hdr.frame_count; i++) {
        ESP_RETURN_ON_FALSE(offsets[i] >= table_end && offsets[i] < offsets[i + 1] &&
                            offsets[i + 1] <= hdr.audio_offset, ESP_ERR_INVALID_SIZE,
                            TAG, "bad offset for frame %lu", i);
    }

    *clip = (clip_t) {
        .width = hdr.width,
        .height = hdr.height,
        .fps = hdr.fps,
        .frame_count = hdr.frame_count,
        .frame_offsets = offsets,
        .base = base,
    };
    if (hdr.audio_channels && hdr.audio_size) {
        clip->audio = (const int16_t *)(base + hdr.audio_offset);
        clip->audio_channels = hdr.audio_channels;
        clip->audio_rate = hdr.audio_rate;
        clip->audio_length = hdr.audio_size / (2 * hdr.audio_channels);
    }

    ESP_LOGI(TAG, "%ux%u @ %u fps, %lu frames, audio %u ch %lu Hz %lu samples",
             clip->width, clip->height, clip->fps, clip->frame_count,
             clip->audio_channels, clip->audio_rate, clip->audio_length);
    return ESP_OK;
}
