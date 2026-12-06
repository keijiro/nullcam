#pragma once

// TinyUSB configuration for the NullCam composite device (UVC + UAC2).
// This directory is added to the TinyUSB component's include path from
// main/CMakeLists.txt.

#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef CFG_TUSB_MCU
#error CFG_TUSB_MCU must be defined
#endif

#define CFG_TUSB_RHPORT0_MODE   (OPT_MODE_DEVICE | OPT_MODE_FULL_SPEED)
#define CFG_TUSB_OS             OPT_OS_FREERTOS
#define CFG_TUSB_OS_INC_PATH    freertos/
#define CFG_TUSB_DEBUG          0
#define CFG_TUSB_MEM_SECTION
#define CFG_TUSB_MEM_ALIGN      __attribute__((aligned(4)))

#define CFG_TUD_ENABLED         1
#define CFG_TUD_ENDPOINT0_SIZE  64

//--------------------------------------------------------------------
// Video: one MJPEG camera on an isochronous endpoint
//
// The ESP32-S3 OTG controller has only 1 KB (256 words) of endpoint FIFO:
//   RX 62 + EP0 IN 16 + video IN 161 + audio IN 17 = 256 words.
// With the mono 32 kHz microphone (66-byte packets), the video endpoint
// can take every remaining word: 644 bytes per 1 ms frame, of which 642
// are JPEG data after the 2-byte payload header.
//--------------------------------------------------------------------

#define CFG_TUD_VIDEO                       1
#define CFG_TUD_VIDEO_STREAMING             1
#define CFG_TUD_VIDEO_STREAMING_EP_BUFSIZE  644

//--------------------------------------------------------------------
// Audio: UAC2 mono microphone, configured from the usb_device_uac
// component's Kconfig (see sdkconfig.defaults)
//--------------------------------------------------------------------

#include "tusb_config_uac.h"

#ifdef __cplusplus
}
#endif
