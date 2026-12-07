# NullCam

<img src="docs/nullcam.jpg" alt="NullCam running on an M5Stack CoreS3 SE" width="500">

A project that turns an M5Stack CoreS3 SE into a USB webcam and microphone that keeps looping a prepared video and audio clip.

- USB composite device: UVC (camera) + UAC2 (microphone)
- Video is MJPEG (640x360 at 24 fps by default, up to 24 KB per frame); audio is 32 kHz, 16-bit, mono PCM
- Video and audio are synchronized to a shared clock
- The clip is streamed from `clip.dcv` on the microSD card, or played from flash when there is none
- The LCD shows the clip's thumbnail and properties (resolution, frame rate, length, audio format, source); tap the screen to step the brightness, which is saved across power cycles

Built with ESP-IDF v6.1.1 and TinyUSB. Tested with macOS as the host.

## Documentation

- [Getting started](docs/getting-started.md): hardware, development environment, building, flashing, download mode, restoring the factory firmware
- [Clips](docs/clips.md): making clips with `tools/pack_clip.py`, playing them from microSD or flash, and their constraints
- [Testing](docs/testing.md): checking the device on macOS, dropped frames, and the device's internal counters
- [Development notes](docs/development-notes.md): file layout, history, design decisions, test results, known issues, and next steps
