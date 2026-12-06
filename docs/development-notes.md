# Development notes

## Status (2026-12-06)

Step 1 (a UVC + UAC composite device playing a test clip from flash) is complete and has been verified on macOS.
For step 2 (streaming from microSD), the clip format has been decided (see "Clip format for streaming" below).
To match it, the audio was changed to 32 kHz mono and the video endpoint was enlarged to 644 B. This configuration was verified on macOS with a test clip close to the bandwidth limit (see "Test results" below).

## History

1. Environment setup: installed ESP-IDF v6.1.1 in `~/.espressif/v6.1.1/esp-idf` (moved from the initial `~/esp` to keep it out of the way). Also set up Python 3.13 and ffmpeg.
2. microSD check: 128 GB, FAT32 (MBR), label `M5TAPE`, empty. No need to reformat.
3. Component research and choice of configuration (see "Design decisions" below).
4. Implementation, build, factory firmware backup, flashing.
5. Testing on macOS (see "Test results" below).
6. Decided the clip format for streaming (640x360, 24 fps, up to 24 KiB per frame, 32 kHz mono). Changed the configuration to match, added instrumentation (`diag.c`, `tools/capstat.swift`), tuned the send start time, and verified on macOS.

## Design decisions

### USB configuration

```
Device:    303A:8000 "m5tape", Misc / IAD, serial number = MAC (80456B4E2524)
IAD 0:     UVC 1.5
  itf 0      Video Control (camera terminal → output terminal)
  itf 1      Video Streaming: alt 0 (no bandwidth) / alt 1 (EP 0x81, isochronous IN, 644 B, every 1 ms)
             Formats: one MJPEG format, one frame size, one frame interval
IAD 1:     UAC 2.0 microphone
  itf 2      Audio Control (clock source, input terminal, feature unit, output terminal)
  itf 3      Audio Streaming: alt 0 / alt 1 (EP 0x82, isochronous IN, asynchronous, 66 B, every 1 ms)
             PCM: 16 bit, 1 ch, 32 kHz
```

- The VID/PID 303A:8000 is the default value of Espressif's usb_device_uvc component, used as-is. This is fine for a personal prototype but must be revisited before distribution.

### Choice of components

- **`espressif/usb_device_uvc` is not used.** This component injects its own `tusb_config.h` and `usb_descriptors.c` into TinyUSB and locks the configuration to UVC only. There is no way to combine it with UAC.
  - However, the structure of the video task and the endpoint flush in `tud_video_commit_cb` are based on it.
- **`espressif/usb_device_uac` is used in "part mode."** Set `CONFIG_USB_DEVICE_UAC_AS_PART=y` and `skip_tinyusb_init = true`.
  - The project handles TinyUSB initialization and descriptors.
  - The component handles UAC2 class requests (clock, volume) and sending data to the microphone (a task that calls `input_cb` every 10 ms).
  - The audio descriptor uses `TUD_AUDIO_DESCRIPTOR` from this component's `tusb_uac/uac_descriptors.h` as-is.
  - `CFG_TUD_AUDIO_FUNC_1_DESC_LEN` is also determined by this component, so the length must not be changed independently.
- `main/CMakeLists.txt` adds the following two directories to the TinyUSB library's PUBLIC include path:
  - `main/usb` (where `tusb_config.h` lives)
  - usb_device_uac's `tusb_uac/`

### Entering download mode from software

The firmware accepts a vendor control request on EP0 (`bmRequestType 0x40`, `bRequest 0xDF`, no data) and reboots into ROM download mode (`tud_vendor_control_xfer_cb` in `usb_device.c`). `tools/enter_download.py` sends it.

- No interface or endpoint is added, so the FIFO budget is unchanged. TinyUSB routes vendor-type requests to `tud_vendor_control_xfer_cb` even without `CFG_TUD_VENDOR`.
- The reboot runs in a separate task after the status stage, so the host sees the request complete: `tud_disconnect()`, then clear `RTC_CNTL_SW_HW_USB_PHY_SEL` (returns the PHY to USB-Serial/JTAG), set `RTC_CNTL_FORCE_DOWNLOAD_BOOT`, `esp_restart()`.
  - Both registers are in the RTC domain and survive `esp_restart()`. Without clearing the PHY selection, the ROM would come up with the PHY still on USB-OTG.
- The ROM clears the force-download bit, so esptool's normal hard reset after flashing boots the firmware (verified 2026-12-06). Unlike the long press, GPIO0 is not held low.
- Anyone with access to the USB port can reboot the device this way. Revisit before distribution, together with the VID/PID.

### Endpoint FIFO budget (important constraint)

The ESP32-S3 USB-OTG (DWC2) has only 1 KB (256 words) of FIFO in total, and at most 5 IN endpoints including EP0.

| Use | Words |
|---|---|
| RX FIFO (computed from EP0 64 B) | 62 |
| EP0 IN | 16 |
| Video IN (644 B) | 161 |
| Audio IN (66 B = 32 samples × 2 B + 1 sample of headroom) | 17 |
| **Total** | **256 / 256** |

This determines the following:

- The video endpoint cannot exceed 644 B. Excluding the UVC payload header (2 B), video bandwidth is limited to 642 KB/s.
- In the previous configuration (48 kHz stereo audio, 196 B = 49 words), video was limited to 512 B (128 words).
- To add CDC (serial console) or similar, the only option is to shrink the video endpoint.
  - CDC needs a notification IN of 8 B, a data IN of 64 B, and a data OUT of 64 B. Adding it does not change the RX FIFO (the largest OUT is 64 B, the same as EP0), but the IN FIFO grows by 18 words. Video would then have to shrink to 143 words, 572 B. The number of IN endpoints would also hit the limit of exactly 5.
- Both video and audio allocate their FIFO only once with `usbd_edpt_iso_alloc`, so starting and stopping the stream does not consume FIFO.

The calculation is based on `dfifo_alloc` and `calc_device_grxfsiz` in TinyUSB's `src/portable/synopsys/dwc2/dcd_dwc2.c`; `ep_fifo_size = 1024` is defined in `dwc2_esp32.h`.

### Video frame descriptors

- The frame interval is a single "discrete" value (bFrameIntervalType = 1), so that the host cannot choose a different frame rate.
- TinyUSB's `TUD_VIDEO_DESC_CS_VS_FRM_MJPEG_DISC` emits the frame interval values as-is without splitting them into bytes (a bug). Because of this, `VS_FRM_MJPEG` in `usb_descriptors.c` builds it manually.
- The configuration descriptor is kept in RAM. At boot, `usb_descriptors_init()` reads the clip header and rewrites the following fields:
  - wWidth, wHeight
  - Bitrate
  - dwMaxVideoFrameBufferSize (width × height × 2)
  - Frame interval

### Clip format and loading

- `.dcv` is a simple format: a header (32 B), a frame offset table, concatenated JPEGs, then PCM. Details are in `tools/pack_clip.py`.
- The audio is trimmed or padded with silence so that its length is exactly "frame count ÷ fps" seconds.
- The `clip` partition (0x300000, 13 MB) is memory-mapped with `esp_partition_mmap`, and pointers into it are passed directly to `tud_video_n_frame_xfer` (no copy).
  - TinyUSB's video class only copies from the source into the endpoint buffer and does not modify the source (`_prepare_in_payload` in `video_device.c`), so read-only memory is fine.

### Clip format for streaming (decided 2026-12-06)

In preparation for streaming from microSD, the standard clip format was set as follows:

| Item | Value |
|---|---|
| Video | MJPEG, 640x360, 24 fps |
| Max frame size | 24576 B (24 KiB). Peak 590 KB/s, about 4.7 Mb/s |
| Audio | PCM, 32 kHz, 16 bit, mono (64 KB/s) |
| Loop unit | 3 frames (1/8 s), because 32000 ÷ 24 is not an integer |

The max frame size was decided as follows:

- The video task sends one frame at each frame boundary and skips late frames. There is no mechanism to share bandwidth between neighboring frames.
  - So the limit is set by the size of a single frame, not by the average bitrate.
- The frame interval at 24 fps is 41.7 ms. Assuming about 2 ms is lost to wake-up latency and waiting for SOF, 40 packets are usable.
  - 40 × 642 B = 25.7 KB. With a little margin, this became 24 KiB.
- `pack_clip.py` chooses, for each frame, the best quality (the smallest q:v) that fits within the limit.
  - Compared with a fixed quality, this raises the quality of simple scenes.

For reference, frame sizes were measured after converting a detailed live-action 720p video to 640x360 at 24 fps:

| q:v | Average | Max |
|---|---|---|
| 2 | 62 KB | 74 KB |
| 5 | 34 KB | 41 KB |
| 6 | 30 KB | 35 KB |
| 8 | 24 KB | 28 KB |

Applying the 24 KiB limit to 10 seconds of this material gave q:v 7–9 and an average of 4.56 Mb/s.

Reading from microSD requires sustaining about 660 KB/s at peak (video 590 KB/s + audio 64 KB/s) without interruption.

#### Why bulk transfer was considered and deferred

With UVC over bulk transfer, the Full Speed bulk bandwidth (64 B × up to 19 packets per 1 ms) would be available. Even after subtracting audio, 0.9–1.0 MB/s could be expected, and TinyUSB's video class supports bulk. Even so, isochronous was kept for now for the following reasons:

- TinyUSB's DWC2 driver does not use DMA; the CPU writes data into the FIFO.
  - The bulk FIFO is allocated only for the max packet size (64 B).
  - The interrupt fires when the FIFO is completely empty, so it would be refilled by interrupt every 64 B.
  - Therefore there is no guarantee that the actual speed would exceed isochronous (642 KB/s).
  - Allocating a large FIFO only for the video bulk endpoint would require modifying TinyUSB's `dfifo_alloc`.
- The video class reopens the bulk endpoint on every SET_INTERFACE. The DWC2 side has no code to return FIFO when an individual endpoint is closed.
  - So each reopen consumes FIFO and an IN endpoint slot.
- Bulk has no bandwidth guarantee. That fits poorly with the current design, which must finish sending each frame within its frame interval.
- Stopping the stream is signaled by CLEAR_FEATURE(HALT) rather than switching to alt 0. The start/stop handling would need to be rewritten.
- It has not been checked whether bulk UVC works on macOS.

Since the max frame size is set by a `pack_clip.py` argument, the clip format itself does not depend on the transfer type. Bulk will be reconsidered after the issues above are tested experimentally.

### Video/audio synchronization

- Both are based on an `esp_timer` that runs continuously from boot. Like a live broadcast, whenever the stream is opened, playback starts from "the position corresponding to the current time."
- Video: the frame given by `frame = floor(t × fps) mod N` is sent at each frame boundary. When a transfer is late, frames are skipped so that delay does not accumulate.
  - The send start is aligned exactly to the boundary. After sleeping in tick units, the remaining sub-millisecond time is busy-waited (`wait_until`).
    - macOS uses the arrival time of a frame's first packet as that frame's timestamp, so jitter in the send start becomes timestamp jitter directly.
    - Aligning the send end time instead was also tried, but it was counterproductive: small frames started late and timestamps became irregular.
  - If the boundary has already passed by 1 ms or more when the stream is opened, sending starts at the next boundary. Starting in the middle of a frame would delay the next frame.
- Audio: each time `input_cb` is called, the expected position from the clock `(t × rate) mod L` is compared with the actual read position. If the difference exceeds 20 ms, it jumps to the expected position. At stream start, this always brings it into sync.
- The FreeRTOS tick is 1000 Hz (`CONFIG_FREERTOS_HZ=1000`).

### Console and debugging

- When `usb_device_start()` switches the PHY to USB-OTG, USB-Serial/JTAG (the console) becomes unavailable.
- Failures before that point (such as a missing clip) abort via `ESP_ERROR_CHECK` and cause a reboot loop, while logs keep going to serial. In this state, the board can be reflashed without entering download mode.
- Panics during operation are kept in the coredump partition (`CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH`).
- Runtime state is observed through the counters in `diag.c`. The host can read them as USB string descriptor 0xD0 (`tools/diag.py`).
  - The counters are: frames sent, frames skipped, transfer time, send start delay from the boundary, and isochronous packets that failed to send.
  - Failed packets are counted by wrapping TinyUSB's `dcd_event_handler` at link time (`-Wl,--wrap`), because TinyUSB's class drivers ignore these failures.

## Test results (2026-12-06, macOS, step 1: 320x240, 15 fps, 48 kHz stereo)

- `system_profiler SPUSBHostDataType`: recognized as m5tape (303A:8000, 12 Mb/s, serial number 80456B4E2524).
- AVFoundation: "m5tape Video" and "m5tape Audio" (2 input channels, 48000 Hz) were listed.
- Result of a 5-second ffmpeg capture (test clip):
  - Video: 320x240, 15 fps, 73 frames in 4.87 seconds. The captured frames looked correct.
  - White flashes: 0.467, 1.467, 2.467… s. Exactly 1.000 s apart.
  - Beeps: 0.451, 1.451, 2.451… s. Exactly 1.000 s apart.
  - Audio leads video by about 16 ms. That is less than one frame (67 ms), so it is not a problem.

The flash and beep times were measured with the following commands:

```sh
ffprobe -v error -f lavfi -i "movie=cap.mp4,signalstats" \
  -show_entries frame=pts_time:frame_tags=lavfi.signalstats.YAVG -of csv=p=0 \
  | awk -F, '$2>200 {printf "%.3f ", $1}'
ffmpeg -i cap.mp4 -af silencedetect=n=-30dB:d=0.05 -f null - 2>&1 | grep silence_end
```

## Test results (2026-12-06, macOS, 640x360, 24 fps, 32 kHz mono)

The test clip (`pack_clip.py --test`) was used. Moving noise is added to every frame, so frames are close to the limit (average 20.4 KB, max 23.5 KB, 37 packets).

- **Recognition:** recognized as 640x360 24 fps video and a 32 kHz mono microphone.
- **Device side (`tools/diag.py`):**
  - The longest frame transfer was 37.3 ms, within the 41.7 ms frame interval. One packet is sent every 1 ms.
  - The send start delay from the boundary was at most 11 µs. No frames were skipped.
  - No isochronous send failures occurred during streaming. The single failure counted after stopping the stream is the packet that was in flight at the moment it stopped.
- **Host side (`tools/capstat.swift`, 20 seconds × 6 runs):**
  - AVFoundation dropped no frames.
  - All intervals were 41/42 ms, except that the gap between frame 0 and frame 1 right after the stream started was 83 ms every time.
    - Since the device sends on time, macOS appears to discard one frame right after starting. It happens only once at start, so it was not pursued.
- **Synchronization (10-second ffmpeg capture):**
  - White flashes and beeps were both exactly 1.000 s apart.
  - Audio lags video by 17 ms. That is less than one frame (42 ms), so it is not a problem.

### Investigation: dropped frames seen with ffmpeg

At first, dropped frames were counted from ffmpeg captures. The number of drops varied widely between captures (0–46 in 30 seconds). Investigation found two causes:

- **Drops on the ffmpeg side:**
  - ffmpeg's avfoundation input holds only one received frame at a time. If the next frame arrives before it is read, the previous frame is silently overwritten.
  - When frames were received directly through AVFoundation (`capstat`), none were dropped.
  - When counting dropped frames, use `capstat`, not ffmpeg.
- **Send start jitter:**
  - At the time, the send start jittered by up to about 1 ms due to tick rounding. Also, right after the stream started, the first frame could be delayed significantly while waiting on the transfer.
  - Since macOS uses the arrival time of the first packet as the frame timestamp, this turned directly into timestamp irregularity.
  - Fixed with the method described in "Video/audio synchronization" above.

## Known issues and concerns

- **UAC channel layout:** usb_device_uac's microphone descriptor declares only `AUDIO_CHANNEL_CONFIG_FRONT_CENTER` even with 2 channels; FL|FR would be correct. macOS recognizes it as 2 channels, so there is no practical harm.
- **UAC volume and mute requests:** even in a microphone-only configuration, usb_device_uac allocates the mute/volume arrays with only speaker channel count + 1 (= 1 element). Requests for channel 2 and above therefore overwrite the start of the adjacent `mic_buf1`. Practically harmless.
  - The host's volume and mute are not applied to the outgoing audio (`set_volume_cb` and similar are not registered).
- **TinyUSB warning:** `audio_device.c` emits an unused-variable warning (because the speaker OUT is not used in this configuration). Harmless.
- **Material with a mismatched sample rate:** audio with a sample rate different from the device setting (32 kHz) is sent without conversion, with only a warning log. Using `pack_clip.py`'s defaults always produces 32 kHz.
- **No FIFO headroom:** all 256 FIFO words are used. Adding an endpoint requires shrinking the video endpoint.
- **Reflashing hassle:** every firmware rewrite requires two button operations: a long press to enter download mode, then a short press after flashing to boot normally.
  - After a long press, the chip returns to download mode even when the flashing tool resets it (`boot:0x23`).
  - Runtime logs are not visible. Use the counters in `diag.c` instead.
- **One frame right after stream start:** on macOS, one frame is missing right after the start every time (see "Test results" above).
- **PSRAM:** not used. Whether it is present and how large it is have not been checked yet (it should be present according to the product specs).

## Next steps

### Step 2: read clips from microSD

- One possible design: put `clip.dcv` in the root of the SD card (`M5TAPE`) and open it at boot. If there is no SD card or it cannot be read, fall back to the `clip` partition in flash.
- Things to check about the CoreS3's SD setup (the following is from memory and unverified):
  - The SD card shares an SPI bus with the LCD (SCK 36, MOSI 37, MISO 35, SD CS 4, LCD CS 3). MISO on GPIO35 apparently also serves as the LCD's D/C.
  - Whether SD power goes through an LDO on the AXP2101 (power management IC, I2C: SDA 12, SCL 11, address 0x34). If so, it must be enabled at boot.
  - The `espressif/m5stack_core_s3` BSP (or its noglib variant) might handle SD mounting and power.
- Decide on the loading approach:
  - Read from SD frame by frame: prepare a double buffer in RAM. Note that each buffer must be kept until its transfer finishes.
  - Load the whole clip into PSRAM: the same zero-copy path as now can be used, but the length is limited by the PSRAM size.
- Audio uses the same format, so make the reading part of `clip.c` replaceable.
- The required read speed is about 660 KB/s at peak (see "Clip format for streaming" above). If the SD card is connected over SPI, measure first whether this speed is achievable.

### Later candidates

- **Reflashing without buttons:** for example:
  - Add CDC and reboot when connected at 1200 bps. This costs FIFO budget, though.
  - On a USB vendor request from the host, switch back to USB-Serial/JTAG and reboot into download mode.
- **Show status on the LCD:** mount state, stream state, clip info, and so on. This also compensates for the lack of visible logs.
- **Implement the UAC descriptors and class handling in-house:** fixes the channel layout and array issues above.
