#pragma once

#include "esp_err.h"
#include "clip.h"

// Start the UAC microphone stream fed from the clip's audio track.
// The clip must outlive the device.
esp_err_t audio_start(const clip_t *clip);
