// NullCam: M5Stack CoreS3 SE as a USB webcam + microphone that loops a
// pre-made clip.

#include "esp_check.h"
#include "esp_log.h"
#include "audio.h"
#include "clip.h"
#include "diag.h"
#include "display.h"
#include "sdcard.h"
#include "usb_descriptors.h"
#include "usb_device.h"
#include "video.h"

static const char *TAG = "main";

#define SD_CLIP_PATH  SDCARD_MOUNT_POINT "/clip.dcv"
#define SD_FREQ_KHZ   20000  // 1.38 MB/s measured; a 40 MHz remount failed

// Plays clip.dcv from the SD card if there is one, else the clip in flash.
static esp_err_t open_clip(clip_t *clip)
{
    esp_err_t err = sdcard_mount(SD_FREQ_KHZ);
    g_diag_sd.mount = err;
    if (err == ESP_OK) {
        err = clip_open_file(SD_CLIP_PATH, clip);
        g_diag_sd.open = err;
        if (err == ESP_OK) {
            g_diag_sd.source = 'S';
            return ESP_OK;
        }
    }
    ESP_LOGW(TAG, "no clip on the SD card (%s): playing the flash clip", esp_err_to_name(err));
    return clip_open_partition("clip", clip);
}

void app_main(void)
{
    static clip_t clip;

    // Failures up to here still reach the USB-Serial/JTAG console.
    ESP_ERROR_CHECK(open_clip(&clip));
    // The LCD is only a status screen: play on without it.
    esp_err_t err = display_start(&clip, g_diag_sd.source == 'S');
    g_diag_sd.lcd = err;
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "no LCD (%s)", esp_err_to_name(err));
    }
    clip_thumbnail_release(&clip);
    uint32_t max_frame_size = 0;
    for (uint32_t i = 0; i < clip.frame_count; i++) {
        uint32_t size = clip.frame_offsets[i + 1] - clip.frame_offsets[i];
        if (size > max_frame_size) {
            max_frame_size = size;
        }
    }
    usb_descriptors_init(clip.width, clip.height, clip.fps, max_frame_size);
    ESP_ERROR_CHECK(audio_start(&clip));
    video_start(&clip);
    ESP_ERROR_CHECK(usb_device_start());
}
