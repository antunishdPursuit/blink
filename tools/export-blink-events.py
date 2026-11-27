#!/usr/bin/env python3
"""Read and validate Blink's redacted event log over USB."""
import argparse
import re
import time

import serial

RECORD = re.compile(rb"BLINK_EVENT (\d+ \d+ [0-3] -?\d+)")
END = re.compile(rb"BLINK_EVENT_END count=(\d+) bytes=(\d+) checksum=([0-9a-f]{8})")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    args = parser.parse_args()
    rows = []
    with serial.Serial(port=None, baudrate=115200, timeout=0.2, write_timeout=2) as device:
        device.port = args.port
        device.dtr = device.rts = True
        device.open()
        device.rts = device.dtr = False
        device.write(b"live events\n")
        deadline = time.monotonic() + 5
        buffer = bytearray()
        while time.monotonic() < deadline:
            buffer.extend(device.read(256))
            while b"\n" in buffer:
                at = buffer.index(b"\n")
                line = bytes(buffer[:at]).rstrip(b"\r")
                del buffer[:at + 1]
                row = RECORD.fullmatch(line)
                if row:
                    rows.append(row[1] + b"\n")
                    continue
                footer = END.fullmatch(line)
                if not footer:
                    continue
                data = b"".join(rows)
                checksum = 2166136261
                for value in data:
                    checksum = ((checksum ^ value) * 16777619) & 0xFFFFFFFF
                if (len(rows), len(data), checksum) != (
                    int(footer[1]), int(footer[2]), int(footer[3], 16)
                ):
                    raise SystemExit("Incomplete or damaged event export.")
                print("sequence uptime_ms kind code")
                print(data.decode("ascii"), end="")
                return
            if len(buffer) > 8192 or len(rows) > 32:
                raise SystemExit("Event export exceeded its bounds.")
    raise SystemExit("CoreS3 did not return the event export footer.")


if __name__ == "__main__":
    main()
