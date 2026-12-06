# Testing (macOS)

## Recognition and capture

```sh
# Check that the device is recognized
system_profiler SPUSBHostDataType | grep -A8 NullCam
ffmpeg -f avfoundation -list_devices true -i ""

# Capture 5 seconds of video and audio
ffmpeg -f avfoundation -framerate 24 -video_size 640x360 \
  -i "NullCam Video:NullCam Audio" -t 5 -c:v libx264 -pix_fmt yuv420p -c:a aac cap.mp4
```

You can also check it with "New Movie Recording" in QuickTime Player by selecting "NullCam Video" as the camera and "NullCam Audio" as the microphone.

## Checking for dropped frames

ffmpeg's avfoundation input holds only one received frame at a time. If the next frame arrives before it is read, the previous frame is silently overwritten. Because of this, a few percent of frames may be missing in each capture even when the device has no problem. To check for dropped frames, use `tools/capstat.swift`, which receives frames directly through AVFoundation.

```sh
swiftc -O tools/capstat.swift -o build/capstat
build/capstat 30          # receive for 30 seconds; show the interval distribution and the number of dropped frames
build/capstat 10 --log    # also show the timestamp of every frame
```

The device's internal counters can be read with `tools/diag.py`. The counters are returned as USB string descriptor 0xD0, so they can be read even while the stream is in use. The meaning of each field is described at the top of the script. Reading them requires pyusb and libusb (see [Python tools environment](getting-started.md#python-tools-environment)).

```sh
DYLD_FALLBACK_LIBRARY_PATH=/opt/homebrew/lib .venv/bin/python tools/diag.py
DYLD_FALLBACK_LIBRARY_PATH=/opt/homebrew/lib .venv/bin/python tools/diag.py --sd   # SD card and read-ahead state
```
