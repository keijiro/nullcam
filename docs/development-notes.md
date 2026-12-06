# Development notes

## Status (2026-12-06)

Step 1 (a UVC + UAC composite device playing a test clip from flash) is complete and has been verified on macOS.
Step 2 (streaming clips from microSD) is implemented and has been verified on macOS with a 30-second test clip close to the bandwidth limit: no missing frames or audio, A/V sync unchanged (see "Test results (step 2)" below).
Not tested yet: live-action material, long clips (minutes), removing the card while playing, and booting without a card (the fallback path itself ran once when the mount failed).

## File layout

```
CMakeLists.txt          Project definition
sdkconfig.defaults      16 MB flash, partitions, PSRAM, UAC (mic 1 ch / 32 kHz / 16 bit), etc.
partitions.csv          nvs / coredump / factory (2.9 MB) / clip (13 MB)
dependencies.lock       Pinned component versions (tinyusb 0.19.0~3, usb_device_uac 1.3.2)
main/
  main.c                Startup: open the clip (SD, else flash) → apply it to the descriptors → audio → video → USB
  clip.c/.h             Validates a .dcv; memory-maps it from flash or streams it from SD; frame/audio access
  clip_stream.c/.h      SD read-ahead: reader task and frame/audio caches that follow the clock
  sdcard.c/.h           microSD: power (AXP2101 ALDO4), SPI bus, FAT mount at /sd
  video.c/.h            UVC: task that sends the frame matching the clock, TinyUSB video callbacks
  diag.c/.h             Runtime counters (readable as USB string descriptor 0xD0)
  audio.c/.h            UAC: sends the clip's audio as a microphone, synchronized to the clock
  usb_device.c/.h       USB PHY switch-over, TinyUSB initialization and task, mount callbacks
  usb_descriptors.c     Composite device descriptors (video frame info is rewritten at boot)
  usb/tusb_config.h     TinyUSB configuration (added to the TinyUSB component's include path)
  usb/usb_descriptors.h Interface numbers, endpoint numbers
tools/pack_clip.py      Clip creation tool
tools/diag.py           Tool to read the device's internal counters
tools/enter_download.py Tool to reboot the running firmware into download mode
tools/capstat.swift     Tool that receives video through AVFoundation and checks frame intervals and drops
assets/nocard.dcv       Default flash clip: "No microSD card inserted" still (640x360, 24 fps, 24 frames, silent mono audio, about 320 KB)
assets/test.dcv         Test clip (640x360, 24 fps, 96 frames, with mono audio, about 2.2 MB); copy it to the card to test
backup/                 Factory firmware backup (16 MB, not tracked by git)
```

## History

1. Environment setup: installed ESP-IDF v6.1.1 in `~/.espressif/v6.1.1/esp-idf` (moved from the initial `~/esp` to keep it out of the way). Also set up Python 3.13 and ffmpeg.
2. microSD check: 128 GB, FAT32 (MBR), label `M5TAPE`, empty. No need to reformat.
3. Component research and choice of configuration (see "Design decisions" below).
4. Implementation, build, factory firmware backup, flashing.
5. Testing on macOS (see "Test results" below).
6. Decided the clip format for streaming (640x360, 24 fps, up to 24 KiB per frame, 32 kHz mono). Changed the configuration to match, added instrumentation (`diag.c`, `tools/capstat.swift`), tuned the send start time, and verified on macOS.
7. Step 2: microSD power and mount, read speed measurement, PSRAM enabled, read-ahead streaming (`sdcard.c`, `clip_stream.c`), verified on macOS.
8. Renamed the project from m5tape to NullCam (USB strings, CMake project, tools, docs). The records above keep the old name as it was at the time.

## Design decisions

### USB configuration

```
Device:    303A:8000 "NullCam", Misc / IAD, serial number = MAC (80456B4E2524)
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
- esptool's hard reset after flashing boots the firmware: for the ESP32-S3 it clears `RTC_CNTL_FORCE_DOWNLOAD_BOOT` itself before resetting (`hard_reset` in esptool's `targets/esp32s3.py`). The ROM does not clear it: a plain RTS reset returns to download mode (`boot:0x23`). Unlike the long press, GPIO0 is not held low.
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
  - dwMaxVideoFrameBufferSize (the clip's largest frame)
  - Frame interval
- **Maximum frame size (fixes frames reaching apps in bunches):** TinyUSB's video class reports width × height × 2 (an uncompressed YUV422 frame) as dwMaxVideoFrameSize in probe/commit, even for MJPEG. At 640x360 that is 460,800 B, about 19 times the largest real frame (24 KB).
  - With that value, macOS delivered frames to apps in bunches of 6 about every 245 ms (presentation times stayed regular), so previews updated only about 4 times a second.
  - At boot, `main.c` finds the clip's largest frame from its offset table. `usb_descriptors.c` puts it in dwMaxVideoFrameBufferSize, and in dwMaxVideoFrameSize of probe/commit replies by wrapping TinyUSB's `tud_control_xfer` at link time (`-Wl,--wrap`). Once the host sends the value back in SET_CUR, TinyUSB keeps it.
  - After the change, frames reach apps 32 ms (sometimes 64 ms) apart. The 24 fps interval (41.7 ms) does not divide evenly into 32 ms steps, so some unevenness remains, but it was judged good enough by eye.

### Clip format and loading

- `.dcv` is a simple format: a header (32 B), a frame offset table, concatenated JPEGs, then PCM. Details are in `tools/pack_clip.py`.
- The audio is trimmed or padded with silence so that its length is exactly "frame count ÷ fps" seconds.
- The `clip` partition (0x300000, 13 MB) is memory-mapped with `esp_partition_mmap`, and pointers into it are passed directly to `tud_video_n_frame_xfer` (no copy).
  - TinyUSB's video class only copies from the source into the endpoint buffer and does not modify the source (`_prepare_in_payload` in `video_device.c`), so read-only memory is fine.
- The video and audio tasks get data through `clip_frame_acquire` / `clip_audio_acquire` (and the matching release), by absolute position on the clock's timeline (frame or sample number since boot). The clip maps that to its own position. Flash and SD clips look the same to the tasks.

### microSD streaming (step 2)

Hardware (pins and power follow Espressif's `m5stack_core_s3` BSP; the BSP itself is not used):

- The card is on SPI3 with the LCD: SCK 36, MOSI 37, MISO 35 (also the LCD's D/C), card CS 4, LCD CS 3. `sdcard.c` drives LCD CS high so the LCD ignores the traffic.
- Card power is ALDO4 of the AXP2101 (I2C SDA 12, SCL 11, address 0x34; register 0x95 = 3.3 V, enable bit 0x08 of register 0x90).
  - At boot ALDO4 was already on (register 0x90 = 0x0B), left by the previous firmware: an ESP reset does not cut the card's power.
  - A card left mid-command by a reset then fails to initialize (`sdmmc_card_init failed (0x103)`, seen once). So `sdcard.c` always cycles ALDO4 off (100 ms) and on at boot.
  - The BSP also drives AW9523 pin P0.4 as "SD_EN". It is not touched here, and the card works without it.
- SPI clock 20 MHz. Measured: 1384 KB/s sequential in 24 KiB reads, slowest read 20.7 ms. That is about twice the 660 KB/s the clip format needs at peak.
  - A remount at 40 MHz in the same boot failed (the error was not recorded); not investigated further.
- PSRAM: 8 MB quad, 80 MHz (`Found 8MB PSRAM device`). Enabled with `CONFIG_SPIRAM_IGNORE_NOTFOUND`, and only explicit `heap_caps` allocations use it.

Reading (`clip_stream.c`):

- `clip.c` reads the header and the whole frame offset table (4 B per frame) into RAM; `clip_stream.c` then opens the file twice, one handle for video and one for audio, so neither has to seek across the file all the time. FATFS fast seek is enabled anyway.
- Playback follows the clock, so what is needed next is known: the frames after the current one, and the audio from the current position on. A reader task (priority 3) keeps two caches filled with that window and always loads whichever missing piece is due first.
  - Video: one slot per frame, sized for the largest frame in the clip.
  - Audio: one slot per 1/8-second block (8 KB at 32 kHz mono).
  - With PSRAM: 2 seconds ahead (49 frame slots, 17 audio slots for the standard format; at most 3 MB per cache). Without PSRAM: 4 + 4 slots in internal RAM.
- Pieces are numbered absolutely and piece n goes to slot n mod (slot count), so a window of consecutive pieces never collides with itself. The window is one slot shorter than the cache, which protects the piece just before it (the video task may still be sending it).
  - When the whole loop fits in the cache, slot = position in the clip, and the card is read only once.
- The consumers hold at most one slot each, under a spinlock; the reader never overwrites a held slot.
- A frame that is not loaded at its boundary is skipped; missing audio is played as silence. Both are counted (`miss=` in `diag.py`).
- Reads start at the sector the piece begins in, so FATFS hands whole sectors to the card driver. The data goes through a 16 KB internal DMA-capable staging buffer and is copied to PSRAM.
- After each load the reader sleeps one tick, so the idle task can run (task watchdog). Costs about 3%.
- The read-ahead runs from boot whether or not a stream is open, so a stream starts with a full window.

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
- The boot log (up to the USB switch-over) can be captured without buttons. In download mode, clear the force-download bit, then reset with RTS and read the port until it disappears:
  ```sh
  esptool --port /dev/cu.usbmodem1101 --after no-reset write-mem 0x6000812C 0 1
  ```
  then, with pyserial: open the port with DTR and RTS low, set RTS high for 0.2 s, set it low, and keep reading.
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

## Test results (2026-12-06, macOS, step 2: SD streaming)

A 30-second test clip (`pack_clip.py --test --duration 30`: 720 frames, average 20.2 KB, max 23.5 KB, 16.5 MB) was put on the card as `clip.dcv`.

- **Without PSRAM (4 + 4 slots, 3 frames ahead):** a 40-second `capstat` capture (one full loop and more): no dropped frames, all intervals 41/42 ms except the known 83 ms after the start. `miss=0/0`. Fewest pieces found loaded ahead: 2 frames / 2 blocks.
- **With PSRAM (49 + 17 slots):** the same results. Fewest loaded ahead: 47 frames / 15 blocks (the window is 48 / 16). Slowest load 22.5 ms, no read errors.
- **Device side:** longest frame transfer 37.3 ms, send start at most 27 µs late, no skipped frames. Same as playing from flash.
- **Synchronization (12-second ffmpeg capture):** white flashes start at 0.958, 1.958, … s and beeps at 0.957, 1.957, … s: exactly 1.000 s apart, within 1 ms of each other.
- `capstat` shows frames arriving at the app in bunches about 245 ms apart (presentation times are regular). This also happened with the flash clip, and was fixed later by reporting the real maximum frame size (see "Video frame descriptors").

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
- **CPU clock:** the CPU runs at 160 MHz (the default). Not a problem so far.
- **Card removal:** the card is opened only at boot. Removing it while playing makes the reader fail (counted in `rerr`) and retry every 100 ms; video freezes on skipped frames and audio goes silent. Re-inserting the card does not recover until a reset. Not tested.
- **Fallback leaks:** if opening the SD clip fails partway (for example out of memory), what was allocated is not freed before falling back to flash. It happens at most once per boot.

## Next steps

### Step 2 follow-ups

- Test with a clip of several minutes, booting without a card, and removing the card while playing.
- Optional: try 40 MHz again (a fresh mount, not a remount) if more read speed is ever needed.

### Later candidates

- **Reflashing without buttons:** for example:
  - Add CDC and reboot when connected at 1200 bps. This costs FIFO budget, though.
  - On a USB vendor request from the host, switch back to USB-Serial/JTAG and reboot into download mode.
- **Show status on the LCD:** mount state, stream state, clip info, and so on. This also compensates for the lack of visible logs.
- **Implement the UAC descriptors and class handling in-house:** fixes the channel layout and array issues above.
