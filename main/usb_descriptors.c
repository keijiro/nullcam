// USB descriptors for the NullCam composite device:
//   interfaces 0-1: UVC 1.5 camera, one MJPEG format with one frame size
//   interfaces 2-3: UAC2 stereo microphone (descriptor from usb_device_uac)
//
// The video descriptor layout follows Espressif's usb_device_uvc component
// (MIT, (c) 2019 Ha Thach, 2020 Jerzy Kasenbreg, 2021 Koji Kitayama,
// 2023 Espressif) with a single discrete frame interval.

#include <stdio.h>
#include <string.h>
#include "esp_mac.h"
#include "tusb.h"
#include "usb_descriptors.h"
#include "diag.h"

#define USB_VID  0x303A
#define USB_PID  0x8000

//--------------------------------------------------------------------+
// Device descriptor
//--------------------------------------------------------------------+

static const tusb_desc_device_t desc_device = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = 0x0200,
    // Interface Association Descriptors are used for both functions
    .bDeviceClass       = TUSB_CLASS_MISC,
    .bDeviceSubClass    = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol    = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor           = USB_VID,
    .idProduct          = USB_PID,
    .bcdDevice          = 0x0100,
    .iManufacturer      = 1,
    .iProduct           = 2,
    .iSerialNumber      = 3,
    .bNumConfigurations = 1
};

uint8_t const *tud_descriptor_device_cb(void)
{
    return (uint8_t const *)&desc_device;
}

//--------------------------------------------------------------------+
// Configuration descriptor
//--------------------------------------------------------------------+

enum {
    STRID_LANGID,
    STRID_MANUFACTURER,
    STRID_PRODUCT,
    STRID_SERIAL,
    STRID_VIDEO,
    STRID_AUDIO_CONTROL,
    STRID_AUDIO_STREAMING,  // TUD_AUDIO_DESCRIPTOR uses its string index + 1
    STRID_COUNT
};

#define ENTITY_CAP_INPUT_TERMINAL   0x01
#define ENTITY_CAP_OUTPUT_TERMINAL  0x02

// Deprecated in UVC 1.5 but still a required field
#define UVC_CLOCK_FREQUENCY  27000000

// Placeholder frame format; usb_descriptors_init() rewrites it from the clip
#define DEFAULT_WIDTH   320
#define DEFAULT_HEIGHT  240
#define DEFAULT_FPS     15

#define VS_FRM_MJPEG_LEN  (TUD_VIDEO_DESC_CS_VS_FRM_MJPEG_DISC_LEN + 4)

// MJPEG frame descriptor with one discrete frame interval. (TinyUSB's
// TUD_VIDEO_DESC_CS_VS_FRM_MJPEG_DISC emits interval values unsplit.)
#define VS_FRM_MJPEG(_width, _height, _fps) \
    VS_FRM_MJPEG_LEN, TUSB_DESC_CS_INTERFACE, VIDEO_CS_ITF_VS_FRAME_MJPEG, \
    /* bFrameIndex */ 1, /* bmCapabilities */ 0, \
    U16_TO_U8S_LE(_width), U16_TO_U8S_LE(_height), \
    /* dwMinBitRate, dwMaxBitRate */ \
    U32_TO_U8S_LE((_width) * (_height) * 16 * (_fps)), \
    U32_TO_U8S_LE((_width) * (_height) * 16 * (_fps)), \
    /* dwMaxVideoFrameBufferSize */ U32_TO_U8S_LE((_width) * (_height) * 2), \
    /* dwDefaultFrameInterval */ U32_TO_U8S_LE(10000000 / (_fps)), \
    /* bFrameIntervalType */ 1, \
    /* dwFrameInterval[0] */ U32_TO_U8S_LE(10000000 / (_fps))

#define VIDEO_DESC_LEN ( \
    TUD_VIDEO_DESC_IAD_LEN \
    + TUD_VIDEO_DESC_STD_VC_LEN \
    + (TUD_VIDEO_DESC_CS_VC_LEN + 1 /* bInCollection */) \
    + TUD_VIDEO_DESC_CAMERA_TERM_LEN \
    + TUD_VIDEO_DESC_OUTPUT_TERM_LEN \
    /* streaming interface, alt 0 */ \
    + TUD_VIDEO_DESC_STD_VS_LEN \
    + (TUD_VIDEO_DESC_CS_VS_IN_LEN + 1 /* bmaControls */) \
    + TUD_VIDEO_DESC_CS_VS_FMT_MJPEG_LEN \
    + VS_FRM_MJPEG_LEN \
    + TUD_VIDEO_DESC_CS_VS_COLOR_MATCHING_LEN \
    /* streaming interface, alt 1 */ \
    + TUD_VIDEO_DESC_STD_VS_LEN \
    + 7 /* endpoint */)

#define VIDEO_DESCRIPTOR(_stridx, _itf, _epin, _epsize) \
    TUD_VIDEO_DESC_IAD(_itf, 2, _stridx), \
    TUD_VIDEO_DESC_STD_VC(_itf, 0, _stridx), \
      TUD_VIDEO_DESC_CS_VC(0x0150, \
          TUD_VIDEO_DESC_CAMERA_TERM_LEN + TUD_VIDEO_DESC_OUTPUT_TERM_LEN, \
          UVC_CLOCK_FREQUENCY, _itf + 1), \
        TUD_VIDEO_DESC_CAMERA_TERM(ENTITY_CAP_INPUT_TERMINAL, 0, 0, 0, 0, 0, 0), \
        TUD_VIDEO_DESC_OUTPUT_TERM(ENTITY_CAP_OUTPUT_TERMINAL, VIDEO_TT_STREAMING, 0, \
                                   ENTITY_CAP_INPUT_TERMINAL, 0), \
    TUD_VIDEO_DESC_STD_VS(_itf + 1, 0, 0, _stridx), \
      TUD_VIDEO_DESC_CS_VS_INPUT(1, \
          TUD_VIDEO_DESC_CS_VS_FMT_MJPEG_LEN + VS_FRM_MJPEG_LEN \
          + TUD_VIDEO_DESC_CS_VS_COLOR_MATCHING_LEN, \
          _epin, 0, ENTITY_CAP_OUTPUT_TERMINAL, 0, 0, 0, 0), \
        TUD_VIDEO_DESC_CS_VS_FMT_MJPEG(1, 1, 0, 1, 0, 0, 0, 0), \
          VS_FRM_MJPEG(DEFAULT_WIDTH, DEFAULT_HEIGHT, DEFAULT_FPS), \
        TUD_VIDEO_DESC_CS_VS_COLOR_MATCHING(VIDEO_COLOR_PRIMARIES_BT709, \
          VIDEO_COLOR_XFER_CH_BT709, VIDEO_COLOR_COEF_SMPTE170M), \
    TUD_VIDEO_DESC_STD_VS(_itf + 1, 1, 1, _stridx), \
      TUD_VIDEO_DESC_EP_ISO(_epin, _epsize, 1)

#define CONFIG_TOTAL_LEN  (TUD_CONFIG_DESC_LEN + VIDEO_DESC_LEN + TUD_AUDIO_DEVICE_DESC_LEN)

// Kept in RAM so the video frame descriptor can be patched at startup
static uint8_t desc_configuration[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN, 0, 500),
    VIDEO_DESCRIPTOR(STRID_VIDEO, ITF_NUM_VIDEO_CONTROL, EPNUM_VIDEO_IN,
                     CFG_TUD_VIDEO_STREAMING_EP_BUFSIZE),
    TUD_AUDIO_DESCRIPTOR(ITF_NUM_AUDIO_CONTROL, STRID_AUDIO_CONTROL, 0, EPNUM_AUDIO_IN, 0),
};

_Static_assert(sizeof(desc_configuration) == CONFIG_TOTAL_LEN, "descriptor length mismatch");

uint8_t const *tud_descriptor_configuration_cb(uint8_t index)
{
    (void)index;
    return desc_configuration;
}

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = v;
    p[1] = v >> 8;
}

static void put_u32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) {
        p[i] = v >> (8 * i);
    }
}

// Largest JPEG frame in the clip, reported as the maximum video frame size
static uint32_t s_max_frame_size;

static void patch_video_frame(uint16_t width, uint16_t height, uint16_t fps,
                              uint32_t max_frame_size)
{
    const uint8_t *end = desc_configuration + sizeof(desc_configuration);
    bool in_video = false;
    for (uint8_t *p = desc_configuration; p < end; p += p[0]) {
        if (p[1] == TUSB_DESC_INTERFACE) {
            in_video = (p[5] == TUSB_CLASS_VIDEO);
        } else if (in_video && p[1] == TUSB_DESC_CS_INTERFACE &&
                   p[2] == VIDEO_CS_ITF_VS_FRAME_MJPEG) {
            uint32_t bitrate = (uint32_t)width * height * 16 * fps;
            uint32_t interval = 10000000 / fps;
            put_u16(p + 5, width);
            put_u16(p + 7, height);
            put_u32(p + 9, bitrate);
            put_u32(p + 13, bitrate);
            put_u32(p + 17, max_frame_size);
            put_u32(p + 21, interval);
            put_u32(p + 26, interval);
        }
    }
}

//--------------------------------------------------------------------+
// String descriptors
//--------------------------------------------------------------------+

static char serial_str[13];

static const char *string_desc_arr[STRID_COUNT] = {
    [STRID_MANUFACTURER]    = "NullCam",
    [STRID_PRODUCT]         = "NullCam",
    [STRID_SERIAL]          = serial_str,
    [STRID_VIDEO]           = "NullCam Video",
    [STRID_AUDIO_CONTROL]   = "NullCam Audio",
    [STRID_AUDIO_STREAMING] = "NullCam Audio",
};

// A string descriptor holds at most 126 UTF-16 characters
static uint16_t desc_str[126 + 1];

uint16_t const *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    (void)langid;
    size_t count;
    if (index == STRID_LANGID) {
        desc_str[1] = 0x0409;  // English
        count = 1;
    } else if (index == DIAG_STRING_INDEX || index == DIAG_SD_STRING_INDEX) {
        char text[127];
        count = index == DIAG_STRING_INDEX ? diag_format(text, sizeof(text))
                                           : diag_sd_format(text, sizeof(text));
        for (size_t i = 0; i < count; i++) {
            desc_str[1 + i] = text[i];
        }
    } else {
        if (index >= STRID_COUNT || string_desc_arr[index] == NULL) {
            return NULL;
        }
        const char *str = string_desc_arr[index];
        count = strlen(str);
        if (count > 32) {
            count = 32;
        }
        for (size_t i = 0; i < count; i++) {
            desc_str[1 + i] = str[i];
        }
    }
    desc_str[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * count + 2));
    return desc_str;
}

//--------------------------------------------------------------------+

void usb_descriptors_init(uint16_t width, uint16_t height, uint16_t fps,
                          uint32_t max_frame_size)
{
    s_max_frame_size = max_frame_size;
    patch_video_frame(width, height, fps, max_frame_size);

    uint8_t mac[6];
    esp_efuse_mac_get_default(mac);
    snprintf(serial_str, sizeof(serial_str), "%02X%02X%02X%02X%02X%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

//--------------------------------------------------------------------+
// Probe/commit: maximum video frame size
//--------------------------------------------------------------------+

// TinyUSB's video class reports width x height x 2 (an uncompressed
// YUV422 frame) as dwMaxVideoFrameSize, whatever the format. For MJPEG
// that is about 20 times the largest real frame, and macOS seems to size
// its receive buffers from it. Probe and commit replies pass through
// tud_control_xfer (wrapped at link time), where the real maximum is put
// in. Once the host sends it back in SET_CUR, TinyUSB keeps it.
bool __real_tud_control_xfer(uint8_t rhport, tusb_control_request_t const *request,
                             void *buffer, uint16_t len);

bool __wrap_tud_control_xfer(uint8_t rhport, tusb_control_request_t const *request,
                             void *buffer, uint16_t len)
{
    uint8_t selector = tu_u16_high(request->wValue);
    if (s_max_frame_size &&
        request->bmRequestType_bit.direction == TUSB_DIR_IN &&
        request->bmRequestType_bit.type == TUSB_REQ_TYPE_CLASS &&
        request->bmRequestType_bit.recipient == TUSB_REQ_RCPT_INTERFACE &&
        tu_u16_low(request->wIndex) == ITF_NUM_VIDEO_STREAMING &&
        (selector == VIDEO_VS_CTL_PROBE || selector == VIDEO_VS_CTL_COMMIT) &&
        len >= offsetof(video_probe_and_commit_control_t, dwMaxPayloadTransferSize)) {
        ((video_probe_and_commit_control_t *)buffer)->dwMaxVideoFrameSize = s_max_frame_size;
    }
    return __real_tud_control_xfer(rhport, request, buffer, len);
}
