#pragma once

// The CoreS3's LCD (ILI9342C, 320x240): a status screen with the clip's
// thumbnail and properties, and the backlight level, which a tap on the
// touch panel steps through. The level is saved in NVS.

#include <stdbool.h>
#include "esp_err.h"
#include "clip.h"

// Turns the LCD on, draws the screen for the clip (from_sd: where it came
// from) and starts the touch task. The clip's thumbnail is read only
// during this call; free it afterwards. Safe to call while the clip
// streams from the SD card: the SPI bus is taken only for single commands
// and pixel transfers (about 35 ms for the whole screen, under 4 ms for
// the brightness row).
esp_err_t display_start(const clip_t *clip, bool from_sd);
