#!/usr/bin/env python3
"""Print NullCam's run-time counters (USB string descriptor 0xD0).

Needs pyusb and libusb: run with the project venv (.venv/bin/python, see
docs/getting-started.md) and `brew install libusb`.
Reading a string descriptor is a plain control request, so this works
while the camera and microphone are in use.

All times are in microseconds.

  streams   video stream starts (the counters below reset on each)
  frames    frames handed to TinyUSB
  skipped   frame slots never sent because a transfer ran late
  overruns  transfers that took longer than one frame interval
  xfer      longest frame transfer
  late      latest transfer start after its frame boundary
  end       earliest-latest transfer end, from the frame boundary
  vfail     isochronous video packets the driver gave up on
  afail     same, for audio

The first frame of each stream is left out of late and end.

With --sd, prints the SD card state (string 0xD1) instead, counted
since boot:

  src       clip source: S (SD card) or F (flash partition)
  ldo       AXP2101 LDO enable register as found at boot
  mount     esp_err_t of mounting the card (0x0 = OK)
  open      esp_err_t of opening clip.dcv on the card
  lcd       esp_err_t of drawing the "Now playing" screen on the LCD
  psram     PSRAM size in KB
  slots     read-ahead slots: video frames / audio blocks (1/8 s)
  lead      fewest frames / blocks found loaded ahead once the
            read-ahead was first full (-1: not yet)
  rmax      slowest load of one frame or block from the card
  rerr      failed card reads

miss (in the default output) counts frames the video task found not
loaded from the card, and audio reads that found their block missing.
"""

import argparse
import sys
import time

import usb.core
import usb.util

VID, PID = 0x303A, 0x8000
DIAG_INDEX = 0xD0
SD_INDEX = 0xD1


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("-w", "--watch", type=float, metavar="SEC",
                   help="repeat every SEC seconds")
    p.add_argument("--sd", action="store_true",
                   help="print the boot-time SD card results")
    args = p.parse_args()
    index = SD_INDEX if args.sd else DIAG_INDEX
    dev = usb.core.find(idVendor=VID, idProduct=PID)
    if dev is None:
        sys.exit("NullCam not found")
    while True:
        print(usb.util.get_string(dev, index, 0x0409), flush=True)
        if not args.watch:
            break
        time.sleep(args.watch)


if __name__ == "__main__":
    main()
