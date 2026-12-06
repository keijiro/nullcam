#pragma once

// Run-time counters for debugging without a console. The host reads them
// as USB string descriptor DIAG_STRING_INDEX (see tools/diag.py).

#include <stddef.h>
#include <stdint.h>

#define DIAG_STRING_INDEX     0xD0
#define DIAG_SD_STRING_INDEX  0xD1

typedef struct {
    volatile uint32_t streams;        // video stream starts
    volatile uint32_t frames;         // frames handed to TinyUSB
    volatile uint32_t skipped;        // frame slots never sent (transfer ran late)
    volatile uint32_t overruns;       // transfers longer than one frame interval
    volatile uint32_t max_xfer_us;    // longest frame transfer
    volatile uint32_t late_us;        // latest transfer start after its frame boundary
    volatile uint32_t end_min_us;     // earliest and latest transfer end,
    volatile uint32_t end_max_us;     //   measured from the frame boundary
    volatile uint32_t video_fail;     // isochronous IN packets TinyUSB gave up on
    volatile uint32_t audio_fail;
    volatile uint32_t video_missing;  // frames not loaded from the card in time
    volatile uint32_t audio_missing;  // audio reads that found their block missing
} diag_t;

extern diag_t g_diag;

// SD card state (string DIAG_SD_STRING_INDEX). Counted since boot.
typedef struct {
    char source;                  // clip source: 'S' (SD card) or 'F' (flash partition)
    uint16_t ldo_en;              // AXP2101 LDO enable register as found (0xFFFF: unread)
    int32_t mount;                // esp_err_t of the mount
    int32_t open;                 // esp_err_t of opening the clip on the card
    int32_t lcd;                  // esp_err_t of drawing the LCD screen
    uint32_t psram_kb;            // PSRAM size
    uint32_t video_slots;         // read-ahead slots: frames
    uint32_t audio_slots;         //   and audio blocks
    volatile int32_t video_lead_min;  // fewest pieces ready ahead once filled (-1: not yet)
    volatile int32_t audio_lead_min;
    volatile uint32_t read_max_us;    // slowest piece load
    volatile uint32_t read_errors;
} diag_sd_t;

extern diag_sd_t g_diag_sd;

// Formats the counters as one line of ASCII; returns its length.
size_t diag_format(char *buf, size_t size);
size_t diag_sd_format(char *buf, size_t size);
