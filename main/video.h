#pragma once

#include "clip.h"

// Start the UVC streaming task. The clip must outlive the device.
void video_start(const clip_t *clip);
