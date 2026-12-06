# NullCam

A project that turns an M5Stack CoreS3 SE into a USB webcam and microphone that keeps looping a prepared video and audio clip.

- USB composite device: UVC (camera) + UAC2 (microphone)
- Video is MJPEG (640x360 at 24 fps by default, up to 24 KB per frame); audio is 32 kHz, 16-bit, mono PCM
- Video and audio are synchronized to a shared clock
- The clip is streamed from `clip.dcv` on the microSD card, or played from flash when there is none

The development history, design decisions, known issues, and next steps are collected in [docs/development-notes.md](docs/development-notes.md).

## Hardware

| Item | Details |
|---|---|
| Board | M5Stack CoreS3 SE (ESP32-S3 QFN56 rev v0.2, 16 MB flash) |
| USB | Full Speed (12 Mb/s) only |
| Host | Tested on macOS |
| microSD | 128 GB, FAT32 (MBR), label `NULLCAM`. Read over SPI at 20 MHz (about 1.4 MB/s) |
| PSRAM | 8 MB (quad, 80 MHz). Holds the SD read-ahead buffers |

## Development environment

- ESP-IDF v6.1.1: `~/.espressif/v6.1.1/esp-idf` (esp32s3 target only)
- Python 3.13 (Homebrew)
- ffmpeg (Homebrew): used to convert source material

Activate ESP-IDF in each shell:

```sh
. ~/.espressif/v6.1.1/esp-idf/export.sh
```

Things to watch out for when installing ESP-IDF:

- `install.sh` downloads from GitHub extremely slowly (about 150 KB/s). Use Espressif's mirror:
  ```sh
  IDF_GITHUB_ASSETS="dl.espressif.com/github_assets" ./install.sh esp32s3
  ```
- The python3 bundled with macOS (3.9) is too old, and ESP-IDF does not look for python3.14 or later, so `brew install python@3.13` is required.
- If you move the ESP-IDF folder, run `./install.sh esp32s3` again in the new location, because `~/.espressif/idf-env.json` records the target chips per path.

## Building and flashing

```sh
idf.py build
idf.py -p /dev/cu.usbmodem1101 flash
```

`flash` writes the test clip `assets/test.dcv` to the `clip` partition along with the firmware.

### Reflashing (download mode)

Once the firmware is running, the USB port is used by USB-OTG (the camera function). The USB-Serial/JTAG serial port `/dev/cu.usbmodem*` disappears, and logs are no longer visible. To reflash, put the chip into ROM download mode.

From software (no button needed; requires pyusb and libusb, as for `tools/diag.py`):

```sh
DYLD_FALLBACK_LIBRARY_PATH=/opt/homebrew/lib python3 tools/enter_download.py \
  && idf.py -p /dev/cu.usbmodem1101 flash
```

`enter_download.py` sends a vendor control request to the running firmware, which reboots into download mode, and waits for `/dev/cu.usbmodem1101` to appear. After flashing, esptool's hard reset boots the new firmware directly. Use `app-flash` to rewrite only the firmware.

With the reset button (needed when the firmware is not running or does not respond, for example after a crash or with older firmware):

1. Hold the reset button for about 3 seconds, until the internal green LED lights up.
2. When `/dev/cu.usbmodem1101` appears, run `idf.py -p /dev/cu.usbmodem1101 flash`.
3. After flashing, press the reset button briefly once. After a long press, the chip returns to download mode even when the flashing tool resets it (`boot:0x23 DOWNLOAD`), so a short press is needed to boot normally.

About logs:

- Failures that happen before the USB switch-over, such as loading the clip, still appear on the serial console as usual.
- Crashes during operation are saved to the coredump partition. Read them with `idf.py coredump-info` after entering download mode.

### Restoring the factory firmware

Before the first flash, the entire flash (16 MB) was saved to `backup/cores3se-factory.bin` (sha256 `07581184bc71574a5cbc62ca9a4533f38b59d73d32fa337b94c4c14f1ef1f5c9`). Run the following in download mode to restore it:

```sh
esptool --port /dev/cu.usbmodem1101 write-flash 0 backup/cores3se-factory.bin
```

## Making clips

`tools/pack_clip.py` uses ffmpeg to convert a video into a clip in `.dcv` format. The format is described in the comment at the top of the script.

```sh
# From your own video (defaults: 640x360, 24 fps, up to 24 KB per frame, 32 kHz mono)
python3 tools/pack_clip.py input.mov -o assets/myclip.dcv

# Test pattern (4 seconds): a white flash and a 1 kHz beep every second.
# Moving noise is added so that frames are close to the size limit (for bandwidth testing)
python3 tools/pack_clip.py --test -o assets/test.dcv
```

Main options:

- `--width`, `--height`, `--fps`
- `--max-frame-bytes`: the JPEG size limit per frame (default 24576). For each frame, the best quality that fits within this limit is chosen.
- `--quality`: the highest quality to try (q:v, default 2; 2 is the best quality, 31 the worst)
- `--duration`, `--rate`, `--channels`, `--no-audio` (`--no-audio` is required when the source video has no audio)

The conversion prints the average and maximum frame sizes, the average bitrate, and the number of frames at each quality (q:v).

### Playing a clip from the microSD card

Copy the clip to the root of the card as `clip.dcv`, then insert the card and reset the device:

```sh
cp assets/myclip.dcv /Volumes/NULLCAM/clip.dcv
dot_clean /Volumes/NULLCAM   # remove macOS's ._ files (optional)
```

- At boot, the firmware mounts the card and opens `clip.dcv`. If there is no card, no file, or the file is not a valid clip, it plays the clip in the `clip` flash partition instead.
- The card is read only at boot: to change the clip, swap the card and reset. Removing the card while playing makes video freeze and audio go silent.
- The length is limited only by the card (and FAT32's 4 GB file size limit). The firmware keeps about 2 seconds ahead in PSRAM.
- Whether the card was used, and how the read-ahead is doing, can be checked with `tools/diag.py --sd` (see "Testing" below).

### Flashing a clip

There are two ways to flash a clip you made:

- Change the file to flash: change the path given to `esptool_py_flash_to_partition` in `main/CMakeLists.txt`.
- Flash it directly: run the following in download mode.
  ```sh
  esptool --port /dev/cu.usbmodem1101 write-flash 0x300000 assets/myclip.dcv
  ```

Constraints on clips:

- The `clip` partition is 13 MB (bytes 0x300000 to 0xD00000). There is no such limit on the SD card.
- Video bandwidth is limited to 642 KB/s (642 B every 1 ms). Each frame must be sent completely within its frame interval. At 24 fps that is about 25.7 KB; the default `--max-frame-bytes` of 24576 leaves some margin below this. Frames that cannot be sent in time are skipped.
- When changing the resolution or fps, set `--max-frame-bytes` to about 642 × (1000 ÷ fps − 2) or less.
- The loop length must correspond to a whole number of audio samples. `pack_clip.py` trims the frame count automatically to satisfy this (in units of 3 frames at 24 fps and 32 kHz).
- The audio sample rate must match the device setting (32 kHz). Otherwise, the audio is sent as-is without conversion. Stereo clips are mixed down to mono when sent.
- The resolution and fps are applied from the clip header to the USB configuration (descriptors) at boot. There is no need to rebuild the firmware.

## Testing (macOS)

```sh
# Check that the device is recognized
system_profiler SPUSBHostDataType | grep -A8 NullCam
ffmpeg -f avfoundation -list_devices true -i ""

# Capture 5 seconds of video and audio
ffmpeg -f avfoundation -framerate 24 -video_size 640x360 \
  -i "NullCam Video:NullCam Audio" -t 5 -c:v libx264 -pix_fmt yuv420p -c:a aac cap.mp4
```

You can also check it with "New Movie Recording" in QuickTime Player by selecting "NullCam Video" as the camera and "NullCam Audio" as the microphone.

### Checking for dropped frames

ffmpeg's avfoundation input holds only one received frame at a time. If the next frame arrives before it is read, the previous frame is silently overwritten. Because of this, a few percent of frames may be missing in each capture even when the device has no problem. To check for dropped frames, use `tools/capstat.swift`, which receives frames directly through AVFoundation.

```sh
swiftc -O tools/capstat.swift -o build/capstat
build/capstat 30          # receive for 30 seconds; show the interval distribution and the number of dropped frames
build/capstat 10 --log    # also show the timestamp of every frame
```

The device's internal counters can be read with `tools/diag.py`. The counters are returned as USB string descriptor 0xD0, so they can be read even while the stream is in use. The meaning of each field is described at the top of the script. Reading them requires pyusb and libusb.

```sh
pip install pyusb   # libusb: brew install libusb
DYLD_FALLBACK_LIBRARY_PATH=/opt/homebrew/lib python3 tools/diag.py
DYLD_FALLBACK_LIBRARY_PATH=/opt/homebrew/lib python3 tools/diag.py --sd   # SD card and read-ahead state
```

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
assets/test.dcv         Test clip (640x360, 24 fps, 96 frames, with mono audio, about 2.2 MB)
backup/                 Factory firmware backup (16 MB, not tracked by git)
```
