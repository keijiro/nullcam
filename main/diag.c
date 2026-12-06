#include <stdio.h>
#include "esp_attr.h"
#include "tusb.h"
#include "device/dcd.h"
#include "usb_descriptors.h"
#include "diag.h"

diag_t g_diag;
diag_sd_t g_diag_sd = {
    .source = 'F', .ldo_en = 0xFFFF, .video_lead_min = -1, .audio_lead_min = -1,
};

static size_t clamp(int n, size_t size)
{
    return n < 0 ? 0 : ((size_t)n < size ? (size_t)n : size - 1);
}

size_t diag_format(char *buf, size_t size)
{
    // A string descriptor holds at most 126 characters: keep it short
    uint32_t end_min = g_diag.end_min_us == UINT32_MAX ? 0 : g_diag.end_min_us;
    int n = snprintf(buf, size,
                     "streams=%lu frames=%lu skipped=%lu overruns=%lu xfer=%lu late=%lu "
                     "end=%lu-%lu vfail=%lu afail=%lu miss=%lu/%lu",
                     g_diag.streams, g_diag.frames, g_diag.skipped, g_diag.overruns,
                     g_diag.max_xfer_us, g_diag.late_us, end_min, g_diag.end_max_us,
                     g_diag.video_fail, g_diag.audio_fail,
                     g_diag.video_missing, g_diag.audio_missing);
    return clamp(n, size);
}

size_t diag_sd_format(char *buf, size_t size)
{
    int n = snprintf(buf, size,
                     "src=%c ldo=0x%x mount=0x%lx open=0x%lx lcd=0x%lx psram=%lu slots=%lu/%lu "
                     "lead=%ld/%ld rmax=%lu rerr=%lu",
                     g_diag_sd.source, g_diag_sd.ldo_en, g_diag_sd.mount, g_diag_sd.open,
                     g_diag_sd.lcd,
                     g_diag_sd.psram_kb, g_diag_sd.video_slots, g_diag_sd.audio_slots,
                     g_diag_sd.video_lead_min, g_diag_sd.audio_lead_min,
                     g_diag_sd.read_max_us, g_diag_sd.read_errors);
    return clamp(n, size);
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
