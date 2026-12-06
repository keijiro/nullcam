#!/usr/bin/env python3
"""Pack a video file into a NullCam clip (.dcv) using ffmpeg.

Clip layout (all integers little-endian):

  0   char[4]  magic "DCV1"
  4   u16      width
  6   u16      height
  8   u16      fps (integer frames per second)
  10  u16      audio channels (0 = no audio)
  12  u32      audio sample rate
  16  u32      frame count (N)
  20  u32      audio offset (absolute)
  24  u32      audio size in bytes (s16le interleaved)
  28  u32      thumbnail offset (absolute; 0 = no thumbnail)
  32  u32[N+1] frame offsets (absolute); frame i is [off[i], off[i+1])
  ... thumbnail, JPEG frames, then PCM audio

The thumbnail is a still for the device's LCD (320x240): u16 width, u16
height, then width x height RGB565 pixels (u16 each), row by row. It is
taken from the middle third of the clip (the frame with the largest JPEG
there, which passes over flat frames such as flashes and fades), scaled
to fit within 320x200 (the LCD minus a band for a caption), e.g. 320x180
for 16:9.

The audio track is trimmed or padded so it lasts exactly N / fps seconds,
which keeps video and audio in step when the device loops the clip. N is
cut down to a multiple of fps / gcd(fps, rate) so that this is a whole
number of samples (for 24 fps at 32 kHz: a multiple of 3 frames).

Each JPEG frame is encoded at the best quality (lowest q:v, starting from
--quality) that fits in --max-frame-bytes. The device must send a whole
frame within one frame interval over a 642 B/ms isochronous endpoint, so
the default limit (24 KiB) is what fits in 24 fps with a few ms to spare.
"""

import argparse
import collections
import io
import math
import pathlib
import struct
import subprocess
import sys
import tempfile

from PIL import Image, ImageDraw, ImageFont

MAGIC = b"DCV1"
HEADER = struct.Struct("<4sHHHHIIIII")
THUMB_MAX = (320, 200)


def run(cmd):
    result = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if result.returncode != 0:
        sys.stderr.write(result.stderr.decode(errors="replace"))
        sys.exit(f"ffmpeg failed: {' '.join(cmd)}")
    return result.stdout


def render_message(args, tmp):
    """Render args.message as white text centered on black; return the PNG path."""
    image = Image.new("RGB", (args.width, args.height), "black")
    font = ImageFont.load_default(args.height // 9)
    ImageDraw.Draw(image).multiline_text(
        (args.width / 2, args.height / 2), args.message.replace("\\n", "\n"),
        font=font, fill="white", anchor="mm", align="center", spacing=font.size // 3)
    path = tmp / "message.png"
    image.save(path)
    return path


def input_args(args, tmp):
    if args.message:
        # A still text screen with silence, e.g. the default flash clip.
        d = args.duration or 1
        png = render_message(args, tmp)
        audio = f"anullsrc=r={args.rate}:cl=mono:d={d}"
        return (["-loop", "1", "-framerate", str(args.fps), "-t", str(d), "-i", str(png)],
                ["-f", "lavfi", "-i", audio])
    if args.test:
        # Frame counter with a white flash on every second, plus a 1 kHz
        # beep on the same beat: handy for checking A/V sync on the host.
        # Moving noise pushes the frames up to the size limit, so the clip
        # also exercises the video bandwidth.
        w, h, fps, d = args.width, args.height, args.fps, args.duration or 4
        flash = "lt(mod(t\\,1)\\,0.1)"
        video = (f"testsrc=size={w}x{h}:rate={fps}:duration={d},"
                 f"noise=alls=24:allf=t+u,"
                 f"drawbox=t=fill:c=white:enable='{flash}'")
        tone = "if(lt(mod(t,1),0.1),0.5*sin(2*PI*1000*t),0)"
        tones = "|".join([tone] * args.channels)
        audio = f"aevalsrc='{tones}':s={args.rate}:d={d}"
        return (["-f", "lavfi", "-i", video], ["-f", "lavfi", "-i", audio])
    trim = ["-t", str(args.duration)] if args.duration else []
    return (trim + ["-i", args.input], trim + ["-i", args.input])


def encode_frames(args, vin, tmp):
    """Return (frames, q per frame), each frame within args.max_frame_bytes."""
    # Scale and resample once into a lossless intermediate, then encode
    # JPEGs from it at increasing q until every frame fits.
    w, h = args.width, args.height
    vf = (f"scale={w}:{h}:force_original_aspect_ratio=increase,"
          f"crop={w}:{h},fps={args.fps}")
    src = tmp / "src.mkv"
    run(["ffmpeg", "-v", "error", *vin, "-an", "-vf", vf,
         "-c:v", "ffv1", "-pix_fmt", "yuv420p", str(src)])

    frames, qs = None, None
    for q in range(args.quality, 32):
        out = tmp / f"q{q}"
        out.mkdir()
        run(["ffmpeg", "-v", "error", "-i", str(src),
             "-c:v", "mjpeg", "-q:v", str(q), "-pix_fmt", "yuvj420p",
             str(out / "%06d.jpg")])
        paths = sorted(out.glob("*.jpg"))
        if frames is None:
            if not paths:
                sys.exit("no video frames decoded")
            frames, qs = [None] * len(paths), [None] * len(paths)
        for i, path in enumerate(paths):
            if frames[i] is None and path.stat().st_size <= args.max_frame_bytes:
                frames[i], qs[i] = path.read_bytes(), q
        if all(f is not None for f in frames):
            return frames, qs
    over = sum(f is None for f in frames)
    sys.exit(f"{over} frames exceed {args.max_frame_bytes} B even at q:v 31")


def pick_thumbnail_frame(frames):
    """Index of the most detailed frame in the middle third, nearest the middle on ties."""
    n = len(frames)
    middle = range(n // 3, max(n // 3 + 1, 2 * n // 3))
    return max(middle, key=lambda i: (len(frames[i]), -abs(i - n // 2)))


def make_thumbnail(jpeg):
    """Return the thumbnail block for the given JPEG frame."""
    image = Image.open(io.BytesIO(jpeg)).convert("RGB")
    scale = min(THUMB_MAX[0] / image.width, THUMB_MAX[1] / image.height)
    size = (max(1, round(image.width * scale)), max(1, round(image.height * scale)))
    image = image.resize(size, Image.LANCZOS)
    rgb = image.tobytes()
    pixels = [(r >> 3) << 11 | (g >> 2) << 5 | b >> 3
              for r, g, b in zip(rgb[0::3], rgb[1::3], rgb[2::3])]
    return struct.pack(f"<HH{len(pixels)}H", *size, *pixels)


def loop_frame_count(n, fps, rate):
    """Largest count <= n whose duration is a whole number of samples."""
    step = fps // math.gcd(fps, rate)
    return n - n % step


def encode_audio(args, ain, frame_count):
    if args.no_audio:
        return b""
    pcm = run(["ffmpeg", "-v", "error", *ain, "-vn",
               "-ac", str(args.channels), "-ar", str(args.rate),
               "-f", "s16le", "-"])
    bytes_per_frame = 2 * args.channels
    samples = frame_count * args.rate // args.fps
    want = samples * bytes_per_frame
    return pcm[:want].ljust(want, b"\0")


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("input", nargs="?", help="source video (omit with --test)")
    p.add_argument("-o", "--output", required=True, help="output .dcv file")
    p.add_argument("--test", action="store_true", help="generate a test pattern clip")
    p.add_argument("--message", help="generate a still clip showing this text (\\n for new lines)")
    p.add_argument("--width", type=int, default=640)
    p.add_argument("--height", type=int, default=360)
    p.add_argument("--fps", type=int, default=24)
    p.add_argument("--quality", type=int, default=2,
                   help="best MJPEG q:v to try (2=best, 31=worst)")
    p.add_argument("--max-frame-bytes", type=int, default=24576,
                   help="largest JPEG frame allowed")
    p.add_argument("--duration", type=float, help="limit clip length in seconds")
    p.add_argument("--rate", type=int, default=32000, help="audio sample rate")
    p.add_argument("--channels", type=int, default=1, help="audio channels")
    p.add_argument("--no-audio", action="store_true")
    args = p.parse_args()
    generated = args.test or args.message
    if not generated and not args.input:
        p.error("an input file is required unless --test or --message is given")
    if args.test and args.message:
        p.error("--test and --message cannot be used together")

    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        vin, ain = input_args(args, tmp)
        frames, qs = encode_frames(args, vin, tmp)
    n = loop_frame_count(len(frames), args.fps, args.rate)
    if n == 0:
        sys.exit("clip is too short")
    frames, qs = frames[:n], qs[:n]
    audio = encode_audio(args, ain, n)
    thumb_index = pick_thumbnail_frame(frames)
    thumbnail = make_thumbnail(frames[thumb_index])
    thumbnail_offset = HEADER.size + 4 * (n + 1)

    offset = thumbnail_offset + len(thumbnail)
    offsets = []
    for f in frames:
        offsets.append(offset)
        offset += len(f)
    offsets.append(offset)
    audio_offset = offset

    header = HEADER.pack(MAGIC, args.width, args.height, args.fps,
                         0 if args.no_audio else args.channels, args.rate,
                         n, audio_offset, len(audio), thumbnail_offset)
    with open(args.output, "wb") as out:
        out.write(header)
        out.write(struct.pack(f"<{n + 1}I", *offsets))
        out.write(thumbnail)
        for f in frames:
            out.write(f)
        out.write(audio)

    thumb_w, thumb_h = struct.unpack_from("<HH", thumbnail)
    sizes = [len(f) for f in frames]
    total = audio_offset + len(audio)
    avg = sum(sizes) / n
    hist = " ".join(f"{q}:{c}" for q, c in sorted(collections.Counter(qs).items()))
    print(f"{args.output}: {n} frames {args.width}x{args.height}@{args.fps}, "
          f"jpeg avg {avg:.0f} B / max {max(sizes)} B "
          f"({avg * args.fps * 8 / 1e6:.2f} Mb/s), q:v frames {hist}, "
          f"thumbnail {thumb_w}x{thumb_h} (frame {thumb_index}), audio {len(audio)} B, total {total} B")


if __name__ == "__main__":
    main()
