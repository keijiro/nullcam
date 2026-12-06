// UAC microphone stream: plays the clip's audio track in a loop.
//
// The usb_device_uac component pulls 10 ms chunks from mic_input_cb on a
// fixed schedule. The read position is kept locked to the system clock,
// which is the same clock the video task uses to pick frames, so picture
// and sound stay in sync across stream restarts.

#include <stdlib.h>
#include <string.h>
#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "usb_device_uac.h"
#include "usb_descriptors.h"
#include "audio.h"

static const char *TAG = "audio";

#define OUT_CHANNELS  CONFIG_UAC_MIC_CHANNEL_NUM
_Static_assert(CONFIG_UAC_BYTES_PER_SAMPLE == 2, "16-bit samples expected");

static const clip_t *s_clip;
static uint32_t s_pos;  // read position in the clip audio, in samples per channel

static esp_err_t mic_input_cb(uint8_t *buf, size_t len, size_t *bytes_read, void *ctx)
{
    (void)ctx;
    const clip_t *clip = s_clip;
    *bytes_read = len;
    if (!clip->audio) {
        memset(buf, 0, len);
        return ESP_OK;
    }

    // Where the clock says we should be. A jump of more than 20 ms means
    // the stream (re)started or fell behind: snap back to the clock.
    const int32_t length = clip->audio_length;
    int64_t now = esp_timer_get_time();
    int32_t expected = (int32_t)((now * clip->audio_rate / 1000000) % length);
    int32_t drift = expected - (int32_t)s_pos;
    if (drift > length / 2) {
        drift -= length;
    } else if (drift < -length / 2) {
        drift += length;
    }
    if (abs(drift) > (int32_t)clip->audio_rate / 50) {
        s_pos = expected;
    }

    int16_t *out = (int16_t *)buf;
    size_t count = len / (OUT_CHANNELS * sizeof(int16_t));
    const int right = clip->audio_channels > 1 ? 1 : 0;
    for (size_t i = 0; i < count; i++) {
        const int16_t *src = clip->audio + (size_t)s_pos * clip->audio_channels;
#if OUT_CHANNELS > 1
        out[0] = src[0];
        out[1] = src[right];
#else
        // Mono output: mix a stereo clip down
        out[0] = (int16_t)(((int32_t)src[0] + src[right]) / 2);
#endif
        out += OUT_CHANNELS;
        if (++s_pos == (uint32_t)length) {
            s_pos = 0;
        }
    }
    return ESP_OK;
}

esp_err_t audio_start(const clip_t *clip)
{
    s_clip = clip;
    if (clip->audio && clip->audio_rate != CONFIG_UAC_SAMPLE_RATE) {
        ESP_LOGW(TAG, "clip audio is %lu Hz but the device streams %d Hz",
                 clip->audio_rate, CONFIG_UAC_SAMPLE_RATE);
    }
    uac_device_config_t config = {
        .skip_tinyusb_init = true,
        .input_cb = mic_input_cb,
        .spk_itf_num = -1,
        .mic_itf_num = ITF_NUM_AUDIO_STREAMING,
    };
    return uac_device_init(&config);
}
