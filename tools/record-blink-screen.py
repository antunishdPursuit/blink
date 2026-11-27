#!/usr/bin/env python3
"""Record a bounded CoreS3 screen sequence to the Mac while Live is off."""
import argparse
import importlib.util
import json
import subprocess
import time
from pathlib import Path

import serial

ROOT = Path(__file__).resolve().parent.parent
FRAME_LIMIT = 512 * 1024


def decoder():
    path = ROOT / ".build/openai-live-esp32/tools/decode_screen.py"
    spec = importlib.util.spec_from_file_location("decode_screen", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.decode


def capture(device, decode):
    started = time.monotonic()
    device.write(b"live screenshot\n")
    frame = bytearray()
    while len(frame) < FRAME_LIMIT and time.monotonic() - started < 15:
        frame.extend(device.read(min(8192, max(1, device.in_waiting))))
        if b"LVGL_END" in frame:
            return decode(frame.decode("ascii", errors="replace"))
        if b"Command failed:" in frame:
            raise RuntimeError("CoreS3 declined capture. Check that Live is off.")
    raise RuntimeError("CoreS3 did not return a complete screenshot.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--frames", type=int, default=10, choices=range(1, 121), metavar="1..120")
    parser.add_argument("--video", action="store_true", help="Also encode recording.mp4 using ffmpeg")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir(mode=0o700)
    decode = decoder()
    recorded = []
    try:
        with serial.Serial(port=None, baudrate=115200, timeout=0.2, write_timeout=2) as device:
            device.port = args.port
            device.dtr = device.rts = True
            device.open()
            device.rts = device.dtr = False
            started = time.monotonic()
            for index in range(args.frames):
                at = time.monotonic()
                pixels = capture(device, decode)
                name = f"frame-{index:04}.png"
                (args.output / name).write_bytes(pixels)
                recorded.append({"file": name, "elapsed_s": at - started,
                                 "capture_s": time.monotonic() - at})
    finally:
        (args.output / "timing.json").write_text(json.dumps(recorded, indent=2) + "\n")
    duration = time.monotonic() - started
    if args.video:
        playlist = args.output / "frames.ffconcat"
        next_times = [frame["elapsed_s"] for frame in recorded[1:]] + [duration]
        with playlist.open("w") as manifest:
            manifest.write("ffconcat version 1.0\n")
            for frame, end in zip(recorded, next_times):
                manifest.write(f"file {frame['file']}\nduration {end - frame['elapsed_s']:.6f}\n")
            manifest.write(f"file {recorded[-1]['file']}\n")
        subprocess.run(
            ["ffmpeg", "-nostdin", "-v", "error", "-f", "concat", "-safe", "1",
             "-i", "frames.ffconcat", "-pix_fmt", "yuv420p", "recording.mp4"],
            cwd=args.output, check=True,
        )
    print(f"Captured {len(recorded)} frames in {duration:.2f}s ({len(recorded)/duration:.2f} fps).")


if __name__ == "__main__":
    main()
