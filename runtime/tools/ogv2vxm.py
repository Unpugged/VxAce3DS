#!/usr/bin/env python3
"""Convert a movie (usually a game's Movies/*.ogv) to what VxAce3DS plays:
<out>.vxm (JPEG frames, at most 400x240 and 30 fps) and <out>.ogg (Vorbis sound, if the movie has any).

usage: ogv2vxm.py input.ogv output_base [--quality N] [--ffmpeg PATH] [--ffprobe PATH]
  output_base without extension, e.g. romfs/game/Movies/Intro -> Intro.vxm + Intro.ogg

VXM layout (little-endian), read by source/rgss/movie.c:
  "VXM1", u32 width, u32 height, u32 fps_num, u32 fps_den, u32 frame_count,
  frame_count x (u32 offset from file start, u32 size), then the baseline JPEG frames.
"""
import argparse
import fractions
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile

MAX_W, MAX_H, MAX_FPS = 400, 240, 30


def probe(ffprobe, path):
    out = subprocess.run(
        [ffprobe, "-v", "error", "-show_streams", "-of", "json", path],
        check=True, capture_output=True, text=True).stdout
    streams = json.loads(out).get("streams", [])
    video = next((s for s in streams if s.get("codec_type") == "video"), None)
    has_audio = any(s.get("codec_type") == "audio" for s in streams)
    if not video:
        sys.exit(f"{path}: no video stream")
    return video, has_audio


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("input")
    ap.add_argument("output_base")
    ap.add_argument("--quality", type=int, default=5, help="ffmpeg JPEG qscale, 2 (best) to 31 (default 5)")
    ap.add_argument("--ffmpeg", default="ffmpeg")
    ap.add_argument("--ffprobe", default=None)
    a = ap.parse_args()
    ffprobe = a.ffprobe or os.path.join(os.path.dirname(shutil.which(a.ffmpeg) or a.ffmpeg), "ffprobe")

    video, has_audio = probe(ffprobe, a.input)
    src_w, src_h = int(video["width"]), int(video["height"])
    rate = video.get("avg_frame_rate") or video.get("r_frame_rate") or "30/1"
    fps = fractions.Fraction(rate) if rate != "0/0" else fractions.Fraction(30)
    if fps <= 0 or fps > MAX_FPS:
        fps = fractions.Fraction(MAX_FPS)

    scale = min(1.0, MAX_W / src_w, MAX_H / src_h)
    # Even sizes keep the JPEG encoder's chroma subsampling simple.
    w = max(2, int(src_w * scale) // 2 * 2)
    h = max(2, int(src_h * scale) // 2 * 2)

    out_dir = os.path.dirname(os.path.abspath(a.output_base))
    os.makedirs(out_dir, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run(
            [a.ffmpeg, "-v", "error", "-y", "-i", a.input, "-an",
             "-vf", f"fps={fps.numerator}/{fps.denominator},scale={w}:{h}:flags=bicubic,format=yuvj420p",
             "-q:v", str(a.quality), os.path.join(tmp, "f%06d.jpg")],
            check=True)
        frames = sorted(f for f in os.listdir(tmp) if f.endswith(".jpg"))
        if not frames:
            sys.exit(f"{a.input}: ffmpeg produced no frames")

        header = b"VXM1" + struct.pack("<5I", w, h, fps.numerator, fps.denominator, len(frames))
        offset = len(header) + 8 * len(frames)
        table, sizes = [], []
        for f in frames:
            size = os.path.getsize(os.path.join(tmp, f))
            table.append(struct.pack("<2I", offset, size))
            sizes.append(size)
            offset += size
        with open(a.output_base + ".vxm", "wb") as out:
            out.write(header)
            out.write(b"".join(table))
            for f in frames:
                with open(os.path.join(tmp, f), "rb") as src:
                    out.write(src.read())

    if has_audio:
        subprocess.run(
            [a.ffmpeg, "-v", "error", "-y", "-i", a.input, "-vn", "-c:a", "libvorbis", "-q:a", "4",
             a.output_base + ".ogg"],
            check=True)

    print(f"{a.output_base}.vxm: {w}x{h} @ {float(fps):.3f} fps, {len(frames)} frames, "
          f"{offset / 1048576:.1f} MiB{'; sound -> ' + a.output_base + '.ogg' if has_audio else '; no sound'}")


if __name__ == "__main__":
    main()
