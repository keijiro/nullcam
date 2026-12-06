# Getting started

How to set up the development environment, build the firmware, and flash it.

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

### Python tools environment

The scripts in `tools/` use a project-local venv for their Python packages (pyusb for talking to the device, Pillow for `pack_clip.py` and `make_font.py`). pyusb also needs libusb from Homebrew.

```sh
brew install libusb
python3.13 -m venv .venv
.venv/bin/pip install -r requirements.txt
```

Do not `activate` this venv. `export.sh` puts ESP-IDF's own venv first in `PATH`, and stacking another venv on top of it can break `idf.py`. Instead, run the tools with `.venv/bin/python` directly. This works the same whether or not ESP-IDF is activated in the shell.

## Building and flashing

```sh
idf.py build
idf.py -p /dev/cu.usbmodem1101 flash
```

`flash` writes the default clip `assets/nocard.dcv` to the `clip` partition along with the firmware. It is a still screen reading "No microSD card inserted", played when there is no clip on the microSD card (see [clips.md](clips.md)).

### Reflashing (download mode)

Once the firmware is running, the USB port is used by USB-OTG (the camera function). The USB-Serial/JTAG serial port `/dev/cu.usbmodem*` disappears, and logs are no longer visible. To reflash, put the chip into ROM download mode.

From software (no button needed; requires the Python tools environment, see [Python tools environment](#python-tools-environment)):

```sh
DYLD_FALLBACK_LIBRARY_PATH=/opt/homebrew/lib .venv/bin/python tools/enter_download.py \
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
