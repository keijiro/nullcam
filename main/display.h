#pragma once

// The CoreS3's LCD (ILI9342C, 320x240): a fixed "Now playing" screen.

#include "esp_err.h"
#include "clip.h"

// Turns the LCD on and draws "Now playing" above the clip's thumbnail (or
// alone when the clip has none). The screen is drawn once and never
// updated. Safe to call while the clip streams from the SD card: the SPI
// bus is taken only for single commands and the one pixel transfer (about
// 35 ms).
esp_err_t display_show(const clip_t *clip);
