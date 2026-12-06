# NullCam

An ESP-IDF project that turns an M5Stack CoreS3 SE (ESP32-S3) into a looping UVC + UAC2 composite device.
Before starting work, read README.md (overview), the usage docs it links to (docs/getting-started.md, docs/clips.md, docs/testing.md), and docs/development-notes.md (design, current status, next steps).

## Commands

- Activate the environment (per shell): `. ~/.espressif/v6.1.1/esp-idf/export.sh`
- Build: `idf.py build`
- Flash (including the default clip): `idf.py -p /dev/cu.usbmodem1101 flash`
- Python tools venv (once): `python3.13 -m venv .venv && .venv/bin/pip install -r requirements.txt`. Run tools with `.venv/bin/python`; never `activate` it (it would conflict with ESP-IDF's own venv from `export.sh`)
- Make a clip: `.venv/bin/python tools/pack_clip.py <input> -o assets/<name>.dcv` (`--test` for the test pattern)
- Enter download mode and flash: `DYLD_FALLBACK_LIBRARY_PATH=/opt/homebrew/lib .venv/bin/python tools/enter_download.py && idf.py -p /dev/cu.usbmodem1101 flash`

## Constraints to respect

- While the firmware is running, there is no serial port and no log. To reflash, enter download mode with `tools/enter_download.py` (see docs/getting-started.md); if the firmware does not respond, the user must long-press the reset button. Ask the user before flashing.
- The USB-OTG FIFO uses 255 of its 256 words. Before adding or enlarging endpoints, do the math with the budget table in docs/development-notes.md.
- The audio descriptor length must match `TUD_AUDIO_DEVICE_DESC_LEN` in usb_device_uac.
- `backup/cores3se-factory.bin` is the factory firmware backup. Do not delete or overwrite it.
