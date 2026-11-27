#!/usr/bin/env python3
"""Export an existing Blink memo as a local 24 kHz mono WAV over USB."""
import argparse
import os
import re
import time
import wave
from pathlib import Path

import serial


def read_clip(port):
    with serial.Serial(port=None, baudrate=115200, timeout=0.15, write_timeout=2) as device:
        device.port = port
        device.dtr = device.rts = True
        device.open()
        device.rts = device.dtr = False
        device.write(b"live memo-export\n")
        deadline = time.monotonic() + 90
        response = bytearray()
        data = bytearray()
        expected = None
        while time.monotonic() < deadline:
            response.extend(device.read(4096))
            while b"\n" in response:
                end = response.index(b"\n")
                row = bytes(response[:end]).strip()
                del response[:end + 1]
                if expected is None:
                    match = re.fullmatch(rb"MEMO_PCM16 24000 ([0-9]+)", row)
                    if match:
                        expected = int(match[1])
                        if not 0 < expected <= 480_000 or expected % 2:
                            raise SystemExit("The device reported an invalid memo size.")
                    elif b"Command failed:" in row:
                        raise SystemExit("No exportable memo. Record and stop a clip first.")
                elif row == b"MEMO_END":
                    if len(data) != expected:
                        raise SystemExit("The device sent an incomplete memo.")
                    return data
                elif re.fullmatch(rb"(?:[a-f0-9]{2}){1,90}", row):
                    data.extend(bytes.fromhex(row.decode("ascii")))
                    if len(data) > expected:
                        raise SystemExit("The device exceeded its stated memo size.")
            if len(response) > 8192:
                raise SystemExit("The device returned an overlong USB record.")
    raise SystemExit("No complete memo arrived before the deadline.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    data = read_clip(args.port)
    destination = os.open(args.output, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(destination, "wb") as file, wave.open(file, "wb") as wav:
        wav.setnchannels(1)
        wav.setsampwidth(2)
        wav.setframerate(24_000)
        wav.writeframes(data)
    print(f"Saved {len(data) / 48_000:.2f} seconds to {args.output}")


if __name__ == "__main__":
    main()
