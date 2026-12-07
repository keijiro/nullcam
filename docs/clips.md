# Clips

How to make a clip and get it onto the device.

## Making a clip

`tools/pack_clip.py` uses ffmpeg to convert a video into a clip in `.dcv` format. The format is described in the comment at the top of the script.

```sh
# From your own video (defaults: 640x360, 24 fps, up to 24 KB per frame, 32 kHz mono)
.venv/bin/python tools/pack_clip.py input.mov -o assets/myclip.dcv

# Test pattern (4 seconds): a white flash and a 1 kHz beep every second.
# Moving noise is added so that frames are close to the size limit (for bandwidth testing)
.venv/bin/python tools/pack_clip.py --test -o assets/test.dcv

# Still text screen with silence (1 second; "\n" starts a new line).
# This is how the default flash clip was made
.venv/bin/python tools/pack_clip.py --message "No microSD card inserted" -o assets/nocard.dcv
```

Run it with the project venv (see [Python tools environment](getting-started.md#python-tools-environment)); it needs Pillow from it.

Main options:

- `--width`, `--height`, `--fps`
- `--max-frame-bytes`: the JPEG size limit per frame (default 24576). For each frame, the best quality that fits within this limit is chosen.
- `--quality`: the highest quality to try (q:v, default 2; 2 is the best quality, 31 the worst)
- `--duration`, `--rate`, `--channels`, `--no-audio` (`--no-audio` is required when the source video has no audio)

The conversion prints the average and maximum frame sizes, the average bitrate, the number of frames at each quality (q:v), and which frame became the thumbnail.

## Thumbnail

Each clip carries a still for the device's LCD. While the clip plays, the LCD shows it at half size above the clip's properties (resolution, frame rate, length, audio format, source) and the brightness level. Only the brightness row changes after boot: tap the screen to step through five levels.

- The thumbnail is taken from the middle third of the clip: the frame with the largest JPEG there, so flat frames (flashes, fades to black) are passed over.
- It is scaled to fit within 320x200 (320x180 for 16:9) and stored uncompressed as RGB565 (about 115 KB).
- Clips made before the thumbnail was added still play; the LCD then shows only the properties. Older firmware ignores the thumbnail.

## Playing a clip from the microSD card

Copy the clip to the root of the card as `clip.dcv`, then insert the card and reset the device:

```sh
cp assets/myclip.dcv /Volumes/NULLCAM/clip.dcv
dot_clean /Volumes/NULLCAM   # remove macOS's ._ files (optional)
```

- At boot, the firmware mounts the card and opens `clip.dcv`. If there is no card, no file, or the file is not a valid clip, it plays the clip in the `clip` flash partition instead (by default `assets/nocard.dcv`, a "No microSD card inserted" screen; it is also shown when the card is there but the clip is missing or invalid).
- The card is read only at boot: to change the clip, swap the card and reset. Removing the card while playing makes video freeze and audio go silent.
- The length is limited only by the card (and FAT32's 4 GB file size limit). The firmware keeps about 2 seconds ahead in PSRAM.
- Whether the card was used, and how the read-ahead is doing, can be checked with `tools/diag.py --sd` (see [testing.md](testing.md)).

## Flashing a clip

There are two ways to flash a clip you made:

- Change the file to flash: change the path given to `esptool_py_flash_to_partition` in `main/CMakeLists.txt`.
- Flash it directly: run the following in download mode (see [getting-started.md](getting-started.md#reflashing-download-mode)).
  ```sh
  esptool --port /dev/cu.usbmodem1101 write-flash 0x300000 assets/myclip.dcv
  ```

## Constraints on clips

- The `clip` partition is 13 MB (bytes 0x300000 to 0xD00000). There is no such limit on the SD card.
- Video bandwidth is limited to 642 KB/s (642 B every 1 ms). Each frame must be sent completely within its frame interval. At 24 fps that is about 25.7 KB; the default `--max-frame-bytes` of 24576 leaves some margin below this. Frames that cannot be sent in time are skipped.
- When changing the resolution or fps, set `--max-frame-bytes` to about 642 × (1000 ÷ fps − 2) or less.
- The loop length must correspond to a whole number of audio samples. `pack_clip.py` trims the frame count automatically to satisfy this (in units of 3 frames at 24 fps and 32 kHz).
- The audio sample rate must match the device setting (32 kHz). Otherwise, the audio is sent as-is without conversion. Stereo clips are mixed down to mono when sent.
- The resolution and fps are applied from the clip header to the USB configuration (descriptors) at boot. There is no need to rebuild the firmware.
