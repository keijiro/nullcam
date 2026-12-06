#include <stdio.h>
#include "esp_attr.h"
#include "tusb.h"
#include "device/dcd.h"
#include "usb_descriptors.h"
#include "diag.h"

diag_t g_diag;

size_t diag_format(char *buf, size_t size)
{
    // A string descriptor holds at most 126 characters: keep it short
    uint32_t end_min = g_diag.end_min_us == UINT32_MAX ? 0 : g_diag.end_min_us;
    int n = snprintf(buf, size,
                     "streams=%lu frames=%lu skipped=%lu overruns=%lu xfer=%lu late=%lu "
                     "end=%lu-%lu vfail=%lu afail=%lu",
                     g_diag.streams, g_diag.frames, g_diag.skipped, g_diag.overruns,
                     g_diag.max_xfer_us, g_diag.late_us, end_min, g_diag.end_max_us,
                     g_diag.video_fail, g_diag.audio_fail);
    return n < 0 ? 0 : ((size_t)n < size ? (size_t)n : size - 1);
}

// TinyUSB's DWC2 driver reports a dropped isochronous packet as a failed
// transfer, which the class drivers ignore. The link step wraps the
// driver's event entry point (-Wl,--wrap, see CMakeLists.txt) to count them.
void __real_dcd_event_handler(dcd_event_t const *event, bool in_isr);

IRAM_ATTR void __wrap_dcd_event_handler(dcd_event_t const *event, bool in_isr)
{
    if (event->event_id == DCD_EVENT_XFER_COMPLETE &&
        event->xfer_complete.result != XFER_RESULT_SUCCESS) {
        if (event->xfer_complete.ep_addr == EPNUM_VIDEO_IN) {
            g_diag.video_fail++;
        } else if (event->xfer_complete.ep_addr == EPNUM_AUDIO_IN) {
            g_diag.audio_fail++;
        }
    }
    __real_dcd_event_handler(event, in_isr);
}
