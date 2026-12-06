// UVC streaming: sends the clip frame that matches the current time.
//
// Frames are picked from the free-running system clock rather than a
// per-stream counter, so the picture stays aligned with the audio (which
// follows the same clock) and slow transfers drop frames instead of
// drifting.
//
// macOS stamps each frame with the time its first packet arrives, so a
// transfer starts right on its frame boundary (not tick-rounded) to keep
// those stamps evenly spaced.

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "tusb.h"
#include "device/usbd_pvt.h"
#include "usb_descriptors.h"
#include "diag.h"
#include "video.h"

static const char *TAG = "video";

static const clip_t *s_clip;
static TaskHandle_t s_task;

static void wait_until(int64_t t)
{
    int64_t ms = (t - esp_timer_get_time()) / 1000 - 1;
    if (ms > 0) {
        vTaskDelay(pdMS_TO_TICKS(ms));
    }
    // The last stretch is shorter than a tick: spin
    while (esp_timer_get_time() < t) {
    }
}

void tud_video_frame_xfer_complete_cb(uint_fast8_t ctl_idx, uint_fast8_t stm_idx)
{
    (void)ctl_idx;
    (void)stm_idx;
    xTaskNotifyGive(s_task);
}

int tud_video_commit_cb(uint_fast8_t ctl_idx, uint_fast8_t stm_idx,
                        video_probe_and_commit_control_t const *parameters)
{
    (void)ctl_idx;
    (void)stm_idx;
    ESP_LOGI(TAG, "commit: frame %u, interval %lu", parameters->bFrameIndex,
             parameters->dwFrameInterval);
    // A host may close the stream without SET_INTERFACE, leaving a transfer
    // in flight; flush it so the next stream can start.
    usbd_edpt_stall(0, EPNUM_VIDEO_IN);
    usbd_edpt_clear_stall(0, EPNUM_VIDEO_IN);
    usbd_edpt_release(0, EPNUM_VIDEO_IN);
    return VIDEO_ERROR_NONE;
}

static void video_task(void *arg)
{
    const clip_t *clip = s_clip;
    int64_t last = -1;

    for (;;) {
        if (!tud_video_n_streaming(0, 0)) {
            last = -1;
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }

        int64_t now = esp_timer_get_time();
        int64_t frame = now * clip->fps / 1000000;
        if (frame == last) {
            // Wait for the next frame boundary
            wait_until(((frame + 1) * 1000000 + clip->fps - 1) / clip->fps);
            continue;
        }

        int64_t boundary = (frame * 1000000 + clip->fps - 1) / clip->fps;
        if (last < 0 && now - boundary > 1000) {
            // The stream opened mid-period: a frame sent now would hold up
            // the next one. Start on the next boundary instead.
            wait_until(((frame + 1) * 1000000 + clip->fps - 1) / clip->fps);
            continue;
        }

        size_t size;
        const uint8_t *jpeg = clip_frame_acquire(clip, frame, &size);
        if (!jpeg) {
            // Not loaded from the card in time (counted by the clip):
            // skip this frame.
            if (last >= 0) {
                last = frame;
            } else {
                wait_until(((frame + 1) * 1000000 + clip->fps - 1) / clip->fps);
            }
            continue;
        }

        ulTaskNotifyTake(pdTRUE, 0);
        int64_t begin = esp_timer_get_time();
        if (!tud_video_n_frame_xfer(0, 0, (void *)jpeg, size)) {
            clip_frame_release(clip);
            vTaskDelay(1);
            continue;
        }

        // Diagnostics. The first frame of a stream may start up to 1 ms
        // late and follows no earlier frame: leave it out of the timings.
        bool first = last < 0;
        if (first) {
            g_diag = (diag_t){ .streams = g_diag.streams + 1, .end_min_us = UINT32_MAX };
        } else {
            g_diag.skipped += (uint32_t)(frame - last - 1);
            uint32_t late = (uint32_t)(begin - boundary);
            if (late > g_diag.late_us) {
                g_diag.late_us = late;
            }
        }
        g_diag.frames++;

        last = frame;
        // The stream may stop mid-frame; don't wait forever
        bool done = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        clip_frame_release(clip);
        if (done) {
            int64_t end = esp_timer_get_time();
            uint32_t xfer = (uint32_t)(end - begin);
            if (xfer > g_diag.max_xfer_us) {
                g_diag.max_xfer_us = xfer;
            }
            if (xfer > 1000000u / clip->fps) {
                g_diag.overruns++;
            }
            if (!first) {
                uint32_t offset = (uint32_t)(end - boundary);
                if (offset < g_diag.end_min_us) {
                    g_diag.end_min_us = offset;
                }
                if (offset > g_diag.end_max_us) {
                    g_diag.end_max_us = offset;
                }
            }
        }
    }
}

void video_start(const clip_t *clip)
{
    s_clip = clip;
    xTaskCreatePinnedToCore(video_task, "video", 4096, NULL, 5, &s_task, 1);
}
