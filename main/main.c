// m5tape: M5Stack CoreS3 SE as a USB webcam + microphone that loops a
// pre-made clip.

#include "esp_check.h"
#include "audio.h"
#include "clip.h"
#include "usb_descriptors.h"
#include "usb_device.h"
#include "video.h"

void app_main(void)
{
    static clip_t clip;

    // Failures up to here still reach the USB-Serial/JTAG console.
    ESP_ERROR_CHECK(clip_open("clip", &clip));
    usb_descriptors_init(clip.width, clip.height, clip.fps);
    ESP_ERROR_CHECK(audio_start(&clip));
    video_start(&clip);
    ESP_ERROR_CHECK(usb_device_start());
}
