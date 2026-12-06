// Read-ahead for a clip file on the SD card.
//
// Playback follows the free-running clock, so what will be needed next is
// known in advance: the frames after the current one and the audio from
// the current position on. A reader task keeps two caches filled with
// that window, always loading whichever missing piece is due first:
//
//   video  one slot per frame
//   audio  one slot per block of AUDIO_BLOCK_DIV-th of a second
//
// Pieces are numbered absolutely (frame / block count since boot) and a
// piece goes to slot (number mod slot count), so a window of consecutive
// pieces never collides with itself. When a whole loop fits, a slot holds
// the same piece of the clip forever and the card is read only once.
//
// The consumer (video task, audio callback) holds at most one slot at a
// time, and the reader never overwrites a held slot. A piece that is not
// loaded when its time comes is skipped (video) or played as silence
// (audio) and counted in the diagnostics.

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "diag.h"
#include "clip_stream.h"

static const char *TAG = "clip_stream";

#define SECTOR           512
#define AUDIO_BLOCK_DIV  8          // audio block = 1/8 s
#define STAGING_SIZE     (16 * 1024)

// Read-ahead with PSRAM, in seconds and at most this many bytes per cache
#define AHEAD_SECONDS    2
#define CACHE_BUDGET     (3 * 1024 * 1024)
// Without PSRAM, in slots
#define SMALL_VIDEO_SLOTS  4
#define SMALL_AUDIO_SLOTS  4

typedef struct {
    int64_t key;      // the piece in the slot; -1 while empty or loading
    uint8_t *mem;     // sector-aligned file data; the piece starts at skip
    uint32_t skip;
    uint32_t size;
} slot_t;

typedef struct {
    slot_t *slots;
    uint32_t count;   // slots
    uint32_t period;  // pieces in one loop of the clip
    int held;         // slot held by the consumer, -1 if none
    int fd;
    int lead_min;     // fewest pieces ready ahead seen once filled, -1 before
} cache_t;

struct clip_stream {
    cache_t video;
    cache_t audio;
    uint32_t block_samples;  // per channel; the last block of a loop may be shorter
    uint8_t *staging;        // DMA-capable bounce buffer, NULL if the slots are DMA-capable
    portMUX_TYPE lock;
};

// --- Pieces --------------------------------------------------------------

static inline bool whole_loop(const cache_t *c)
{
    return c->count == c->period;
}

static inline int64_t piece_key(const cache_t *c, int64_t piece)
{
    return whole_loop(c) ? piece % c->period : piece;
}

static inline uint32_t piece_slot(const cache_t *c, int64_t piece)
{
    return piece % c->count;
}

// Number of pieces the reader keeps loaded: video from the next frame on,
// audio from the current block on. Outside whole-loop mode, one slot is
// left for the piece just before the window, which the consumer may still
// be using.
static inline uint32_t window(const cache_t *c)
{
    return whole_loop(c) ? c->period : c->count - 1;
}

static void video_piece(const clip_t *clip, int64_t frame, uint32_t *offset, uint32_t *size)
{
    uint32_t i = frame % clip->frame_count;
    *offset = clip->frame_offsets[i];
    *size = clip->frame_offsets[i + 1] - *offset;
}

static void audio_piece(const clip_t *clip, int64_t block, uint32_t *offset, uint32_t *size)
{
    const clip_stream_t *s = clip->stream;
    uint32_t first = (uint32_t)(block % s->audio.period) * s->block_samples;
    uint32_t samples = clip->audio_length - first;
    if (samples > s->block_samples) {
        samples = s->block_samples;
    }
    uint32_t frame_bytes = 2 * clip->audio_channels;
    *offset = clip->audio_offset + first * frame_bytes;
    *size = samples * frame_bytes;
}

// Absolute audio block holding an absolute sample
static int64_t audio_block(const clip_t *clip, int64_t sample)
{
    const clip_stream_t *s = clip->stream;
    int64_t loop = sample / clip->audio_length;
    uint32_t pos = sample % clip->audio_length;
    return loop * s->audio.period + pos / s->block_samples;
}

// Clock time (us) at which a piece starts playing
static int64_t video_due(const clip_t *clip, int64_t frame)
{
    return frame * 1000000 / clip->fps;
}

static int64_t audio_due(const clip_t *clip, int64_t block)
{
    const clip_stream_t *s = clip->stream;
    int64_t loop = block / s->audio.period;
    int64_t sample = loop * clip->audio_length + (block % s->audio.period) * s->block_samples;
    return sample * 1000000 / clip->audio_rate;
}

// --- Consumer side -------------------------------------------------------

static const uint8_t *acquire(clip_stream_t *s, cache_t *c, int64_t piece, uint32_t *size)
{
    const uint8_t *data = NULL;
    uint32_t i = piece_slot(c, piece);
    portENTER_CRITICAL(&s->lock);
    if (c->slots[i].key == piece_key(c, piece)) {
        c->held = i;
        data = c->slots[i].mem + c->slots[i].skip;
        *size = c->slots[i].size;
    }
    portEXIT_CRITICAL(&s->lock);
    return data;
}

static void release(clip_stream_t *s, cache_t *c)
{
    portENTER_CRITICAL(&s->lock);
    c->held = -1;
    portEXIT_CRITICAL(&s->lock);
}

const uint8_t *clip_stream_frame_acquire(const clip_t *clip, int64_t frame, size_t *size)
{
    clip_stream_t *s = clip->stream;
    uint32_t n;
    const uint8_t *data = acquire(s, &s->video, frame, &n);
    if (!data) {
        g_diag.video_missing++;
        return NULL;
    }
    *size = n;
    return data;
}

void clip_stream_frame_release(const clip_t *clip)
{
    release(clip->stream, &clip->stream->video);
}

const int16_t *clip_stream_audio_acquire(const clip_t *clip, int64_t sample, uint32_t *count)
{
    clip_stream_t *s = clip->stream;
    int64_t block = audio_block(clip, sample);
    uint32_t pos = sample % clip->audio_length;
    uint32_t first = (uint32_t)(block % s->audio.period) * s->block_samples;
    uint32_t n;
    const uint8_t *data = acquire(s, &s->audio, block, &n);
    uint32_t channels = clip->audio_channels;
    if (!data) {
        // Report the rest of the block as missing
        uint32_t end = first + s->block_samples;
        *count = (end < clip->audio_length ? end : clip->audio_length) - pos;
        g_diag.audio_missing++;
        return NULL;
    }
    *count = n / (2 * channels) - (pos - first);
    return (const int16_t *)data + (size_t)(pos - first) * channels;
}

void clip_stream_audio_release(const clip_t *clip)
{
    release(clip->stream, &clip->stream->audio);
}

// --- Reader --------------------------------------------------------------

// Reads [offset, offset + size) into a slot, starting at the sector the
// piece begins in so the card driver can transfer straight into the
// (aligned) destination.
static esp_err_t load(clip_stream_t *s, cache_t *c, int64_t piece, uint32_t offset, uint32_t size)
{
    slot_t *slot = &c->slots[piece_slot(c, piece)];
    uint32_t start = offset & ~(SECTOR - 1);
    uint32_t skip = offset - start;
    uint32_t total = (skip + size + SECTOR - 1) & ~(SECTOR - 1);

    if (lseek(c->fd, start, SEEK_SET) != (off_t)start) {
        return ESP_FAIL;
    }
    uint32_t done = 0;
    while (done < skip + size) {
        uint32_t want = total - done;
        uint8_t *dst = slot->mem + done;
        if (s->staging && want > STAGING_SIZE) {
            want = STAGING_SIZE;
        }
        // Past the end of the file, read() just returns less
        ssize_t got = read(c->fd, s->staging ? s->staging : dst, want);
        if (got <= 0) {
            return ESP_FAIL;
        }
        if (s->staging) {
            memcpy(dst, s->staging, got);
        }
        done += got;
    }

    portENTER_CRITICAL(&s->lock);
    slot->skip = skip;
    slot->size = size;
    slot->key = piece_key(c, piece);
    portEXIT_CRITICAL(&s->lock);
    return ESP_OK;
}

// Finds the first piece in [from, from + count) that is not loaded and
// whose slot is free. Returns the number of loaded pieces before it.
static int find_missing(clip_stream_t *s, cache_t *c, int64_t from, uint32_t count, int64_t *piece)
{
    int ready = 0;
    *piece = -1;
    portENTER_CRITICAL(&s->lock);
    for (uint32_t j = 0; j < count; j++) {
        int64_t p = from + j;
        uint32_t i = piece_slot(c, p);
        if (c->slots[i].key == piece_key(c, p)) {
            ready++;
            continue;
        }
        if ((int)i == c->held) {
            continue;  // still in use: try again later
        }
        c->slots[i].key = -1;  // claim it for loading
        *piece = p;
        break;
    }
    portEXIT_CRITICAL(&s->lock);
    return ready;
}

static void note_lead(cache_t *c, int ready, int64_t piece)
{
    if (c->lead_min < 0) {
        // Start tracking once the window has been filled
        if (piece < 0) {
            c->lead_min = ready;
        }
    } else if (ready < c->lead_min) {
        c->lead_min = ready;
    }
}

static void reader_task(void *arg)
{
    const clip_t *clip = arg;
    clip_stream_t *s = clip->stream;
    bool audio = clip->audio_channels != 0;

    for (;;) {
        int64_t now = esp_timer_get_time();

        int64_t frame = now * clip->fps / 1000000 + 1;
        int64_t v_piece;
        int v_ready = find_missing(s, &s->video, frame, window(&s->video), &v_piece);
        note_lead(&s->video, v_ready, v_piece);

        int64_t a_piece = -1;
        if (audio) {
            int64_t block = audio_block(clip, now * clip->audio_rate / 1000000);
            int a_ready = find_missing(s, &s->audio, block, window(&s->audio), &a_piece);
            note_lead(&s->audio, a_ready, a_piece);
        }

        // Load whichever is due first. The other claimed slot stays empty
        // and is found again next round.
        bool do_video = v_piece >= 0 &&
                        (a_piece < 0 || video_due(clip, v_piece) <= audio_due(clip, a_piece));
        cache_t *c = do_video ? &s->video : &s->audio;
        int64_t piece = do_video ? v_piece : a_piece;
        if (piece < 0) {
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }

        uint32_t offset, size;
        if (do_video) {
            video_piece(clip, piece, &offset, &size);
        } else {
            audio_piece(clip, piece, &offset, &size);
        }
        int64_t begin = esp_timer_get_time();
        if (load(s, c, piece, offset, size) != ESP_OK) {
            g_diag_sd.read_errors++;
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        uint32_t took = (uint32_t)(esp_timer_get_time() - begin);
        if (took > g_diag_sd.read_max_us) {
            g_diag_sd.read_max_us = took;
        }
        g_diag_sd.video_lead_min = s->video.lead_min;
        g_diag_sd.audio_lead_min = s->audio.lead_min;
        // Let the idle task run now and then (task watchdog)
        vTaskDelay(1);
    }
}

// --- Setup ---------------------------------------------------------------

static esp_err_t cache_init(cache_t *c, uint32_t count, uint32_t period, uint32_t max_size,
                            uint32_t caps, const char *path)
{
    if (count > period) {
        count = period;
    }
    if (count < 2 && count < period) {
        count = 2;
    }
    c->count = count;
    c->period = period;
    c->held = -1;
    c->lead_min = -1;
    c->fd = open(path, O_RDONLY);
    ESP_RETURN_ON_FALSE(c->fd >= 0, ESP_ERR_NOT_FOUND, TAG, "cannot open %s", path);
    c->slots = calloc(count, sizeof(slot_t));
    ESP_RETURN_ON_FALSE(c->slots, ESP_ERR_NO_MEM, TAG, "no memory");

    // Room for a piece that starts at the end of a sector
    uint32_t slot_size = (max_size + 2 * SECTOR - 1) & ~(SECTOR - 1);
    for (uint32_t i = 0; i < count; i++) {
        c->slots[i].key = -1;
        c->slots[i].mem = heap_caps_aligned_alloc(4, slot_size, caps);
        ESP_RETURN_ON_FALSE(c->slots[i].mem, ESP_ERR_NO_MEM, TAG,
                            "no memory for %lu x %lu B", count, slot_size);
    }
    return ESP_OK;
}

// How many slots of the given size fit the read-ahead time and budget
static uint32_t slot_count(bool psram, uint32_t per_second, uint32_t slot_size, uint32_t small)
{
    if (!psram) {
        return small;
    }
    uint32_t n = AHEAD_SECONDS * per_second + 1;
    uint32_t fit = CACHE_BUDGET / slot_size;
    return n < fit ? n : fit;
}

esp_err_t clip_stream_start(clip_t *clip, const char *path)
{
    clip_stream_t *s = calloc(1, sizeof(*s));
    ESP_RETURN_ON_FALSE(s, ESP_ERR_NO_MEM, TAG, "no memory");
    s->lock = (portMUX_TYPE)portMUX_INITIALIZER_UNLOCKED;
    s->video.fd = s->audio.fd = -1;
    clip->stream = s;

    bool psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM) >= 2 * CACHE_BUDGET;
    uint32_t caps = psram ? MALLOC_CAP_SPIRAM : MALLOC_CAP_DMA;
    if (psram) {
        s->staging = heap_caps_aligned_alloc(4, STAGING_SIZE, MALLOC_CAP_DMA);
        ESP_RETURN_ON_FALSE(s->staging, ESP_ERR_NO_MEM, TAG, "no memory for staging");
    }
    g_diag_sd.psram_kb = heap_caps_get_total_size(MALLOC_CAP_SPIRAM) / 1024;

    uint32_t max_frame = 0;
    for (uint32_t i = 0; i < clip->frame_count; i++) {
        uint32_t n = clip->frame_offsets[i + 1] - clip->frame_offsets[i];
        if (n > max_frame) {
            max_frame = n;
        }
    }
    uint32_t v_slots = slot_count(psram, clip->fps, max_frame, SMALL_VIDEO_SLOTS);
    ESP_RETURN_ON_ERROR(cache_init(&s->video, v_slots, clip->frame_count, max_frame, caps, path),
                        TAG, "video cache");

    if (clip->audio_channels) {
        s->block_samples = clip->audio_rate / AUDIO_BLOCK_DIV;
        if (s->block_samples == 0) {
            s->block_samples = 1;
        }
        uint32_t blocks = (clip->audio_length + s->block_samples - 1) / s->block_samples;
        uint32_t block_size = s->block_samples * 2 * clip->audio_channels;
        uint32_t a_slots = slot_count(psram, AUDIO_BLOCK_DIV, block_size, SMALL_AUDIO_SLOTS);
        ESP_RETURN_ON_ERROR(cache_init(&s->audio, a_slots, blocks, block_size, caps, path),
                            TAG, "audio cache");
    }
    g_diag_sd.video_slots = s->video.count;
    g_diag_sd.audio_slots = s->audio.count;
    ESP_LOGI(TAG, "read-ahead: %lu video slots (max frame %lu B), %lu audio slots, %s",
             s->video.count, max_frame, s->audio.count, psram ? "PSRAM" : "internal RAM");

    BaseType_t ok = xTaskCreate(reader_task, "clip_reader", 6144, clip, 3, NULL);
    ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG, "reader task creation failed");
    return ESP_OK;
}
