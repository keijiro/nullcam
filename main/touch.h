#pragma once

// Touch panel of the M5Stack CoreS3 (SE): FT6336U on the board's I2C bus
// (address 0x38), polled. Only "is the screen touched" is read; no
// coordinates.

#include <stdbool.h>
#include "esp_err.h"

// Releases the controller's reset line (P0.0 of the AW9523) if it is held
// and checks that the controller answers. Blocks up to about 300 ms.
esp_err_t touch_init(void);

// Whether a finger is on the panel now.
esp_err_t touch_is_down(bool *down);
