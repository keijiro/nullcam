#pragma once

#include "esp_err.h"

// Hand the USB port to TinyUSB and start the device stack.
esp_err_t usb_device_start(void);
