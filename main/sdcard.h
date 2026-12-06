#pragma once

// microSD card on the CoreS3's shared SPI bus (with the LCD), mounted as a
// FAT volume at SDCARD_MOUNT_POINT.

#include <stdint.h>
#include "esp_err.h"

#define SDCARD_MOUNT_POINT "/sd"

// Powers the card slot, sets up the SPI bus and mounts the card with the
// given SPI clock.
esp_err_t sdcard_mount(uint32_t freq_khz);
