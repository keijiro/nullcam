#!/usr/bin/env python3
"""Reboot a running NullCam into ROM download mode, without the reset button.

Sends a vendor control request (bRequest 0xDF) on EP0, then waits for the
USB-Serial/JTAG port to appear. Needs pyusb and libusb, like diag.py.

  .venv/bin/python tools/enter_download.py && idf.py -p /dev/cu.usbmodem1101 flash

After flashing, esptool's default hard reset boots the new firmware.
"""

import argparse
import glob
import sys
import time

import usb.core

VID, PID = 0x303A, 0x8000
REQ_ENTER_DOWNLOAD = 0xDF


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("-p", "--port", default="/dev/cu.usbmodem1101",
                   help="serial port to wait for (default: %(default)s)")
    p.add_argument("-t", "--timeout", type=float, default=10.0,
                   help="seconds to wait for the port (default: %(default)s)")
    args = p.parse_args()

    if glob.glob(args.port):
        print(f"{args.port} is already present")
        return
    dev = usb.core.find(idVendor=VID, idProduct=PID)
    if dev is None:
        sys.exit("NullCam not found")
    try:
        # bmRequestType 0x40: host to device, vendor, recipient device
        dev.ctrl_transfer(0x40, REQ_ENTER_DOWNLOAD, 0, 0, None, timeout=1000)
    except usb.core.USBError as e:
        # The device may drop off the bus before the host sees the status.
        if e.errno not in (None, 19, 32):  # ENODEV, EPIPE
            print(f"warning: {e}", file=sys.stderr)

    deadline = time.monotonic() + args.timeout
    while time.monotonic() < deadline:
        if glob.glob(args.port):
            time.sleep(0.5)  # let the port settle
            print(f"download mode: {args.port}")
            return
        time.sleep(0.1)
    sys.exit(f"{args.port} did not appear within {args.timeout} s")


if __name__ == "__main__":
    main()
