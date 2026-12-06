#pragma once

#include <stdint.h>

// Interface numbers
enum {
    ITF_NUM_VIDEO_CONTROL,
    ITF_NUM_VIDEO_STREAMING,
    ITF_NUM_AUDIO_CONTROL,
    ITF_NUM_AUDIO_STREAMING,
    ITF_NUM_TOTAL
};

// Endpoint addresses
#define EPNUM_VIDEO_IN  0x81
#define EPNUM_AUDIO_IN  0x82

// Rewrite the video frame descriptor to match the clip (max_frame_size:
// its largest JPEG frame, also reported in probe/commit), then build the
// serial number string. Call before tusb_init().
void usb_descriptors_init(uint16_t width, uint16_t height, uint16_t fps,
                          uint32_t max_frame_size);
