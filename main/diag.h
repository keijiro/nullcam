#pragma once

// Run-time counters for debugging without a console. The host reads them
// as USB string descriptor DIAG_STRING_INDEX (see tools/diag.py).

#include <stddef.h>
#include <stdint.h>

#define DIAG_STRING_INDEX  0xD0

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
} diag_t;

extern diag_t g_diag;

// Formats the counters as one line of ASCII; returns its length.
size_t diag_format(char *buf, size_t size);
