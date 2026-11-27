#!/usr/bin/env python3
"""Read Blink's status over USB and optionally send it to the paired Codex thread."""
import argparse
import json
import os
import select
import re
import subprocess
import tempfile
import time
from pathlib import Path

import serial

THREAD = os.environ.get("BLINK_CODEX_THREAD", "")
ROOT = Path(__file__).resolve().parent.parent


def open_device(port):
    device = serial.Serial(port=None, baudrate=115200, timeout=0.2, write_timeout=2)
    device.port = port
    device.dtr = device.rts = True
    device.open()
    device.rts = device.dtr = False
    return device


def status(port):
    with open_device(port) as device:
        device.write(b"live status\n")
        deadline = time.monotonic() + 3
        data = bytearray()
        while time.monotonic() < deadline and len(data) < 8192:
            data.extend(device.read(512))
            live = re.search(rb"M5Live: busy=([01]) active=([01]) ", data)
            wifi = re.search(rb"LiveWifi: ready=([01]) associated=([01]) ", data)
            if live and wifi:
                state = "active" if live[2] == b"1" else "busy" if live[1] == b"1" else "off"
                network = "connected" if wifi[1] == b"1" and wifi[2] == b"1" else "unavailable"
                return f"Blink USB status: Live {state}, hotspot {network}."
    raise SystemExit("Blink did not return a complete status over USB.")


def thread_state():
    """Read thread metadata through the running desktop App Server."""
    try:
        with subprocess.Popen(
            ["codex", "app-server", "proxy"], cwd=ROOT,
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
        ) as server:
            def request(message, identifier):
                server.stdin.write(json.dumps(message).encode() + b"\n")
                server.stdin.flush()
                deadline = time.monotonic() + 5
                while time.monotonic() < deadline:
                    if not select.select([server.stdout], [], [], 0.2)[0]:
                        continue
                    line = server.stdout.readline()
                    if not line:
                        break
                    result = json.loads(line)
                    if result.get("id") == identifier:
                        return result.get("result", {})
                return {}

            try:
                hello = request({"id": 1, "method": "initialize",
                                 "params": {"clientInfo": {"name": "blink-usb", "version": "1.0"}}}, 1)
                if not hello:
                    return "unavailable"
                server.stdin.write(b'{"method":"initialized"}\n')
                server.stdin.flush()
                result = request({"id": 2, "method": "thread/read",
                                  "params": {"threadId": THREAD, "includeTurns": False}}, 2)
                return result.get("thread", {}).get("status", {}).get("type", "unavailable")
            finally:
                if server.poll() is None:
                    server.terminate()
    except (OSError, ValueError, subprocess.SubprocessError):
        return "unavailable"


def run_turn(prompt, confirm_idle=False):
    state = thread_state()
    if state == "active":
        return "Thread busy. Wait for it to finish, then send again."
    if state not in ("idle", "notLoaded") and not (state == "unavailable" and confirm_idle):
        return "Codex status unavailable. Check the desktop connection."
    with tempfile.TemporaryDirectory(prefix="blink-codex-") as scratch:
        reply = Path(scratch) / "reply"
        try:
            subprocess.run(
                ["codex", "exec", "resume", "-c", 'sandbox_mode="read-only"',
                 "-c", 'approval_policy="never"', "-o", str(reply), THREAD, prompt],
                cwd=ROOT, stdin=subprocess.DEVNULL,
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                timeout=80, check=True,
            )
            text = reply.read_text()
        except (OSError, subprocess.SubprocessError):
            return "Codex unavailable. Check the thread before retrying."
    return " ".join(text.encode("ascii", errors="replace").decode().split())[:180] or "No reply."


def relay_to_active_thread(directory, token, note):
    # An operator in the active thread supplies the reply. A fresh private
    # directory and per-request filenames prevent replay of an old response.
    (directory / f"{token}.note").write_text(note + "\n")
    reply = directory / f"{token}.reply"
    deadline = time.monotonic() + 75
    while time.monotonic() < deadline:
        if reply.is_file():
            text = reply.read_text()[:720]
            return " ".join(text.encode("ascii", errors="replace").decode().split())[:180] or "No reply."
        time.sleep(0.2)
    return "No thread reply. Check this chat before retrying."


def listen(port, confirm_idle=False, relay_dir=None):
    # Process one explicit device submission per run. There is no automatic
    # retry after an ambiguous CLI failure or a USB disconnect.
    print("Waiting for one tap on Send. " +
          ("The active thread can reply." if relay_dir else "Keep the paired thread idle."),
          flush=True)
    with open_device(port) as device:
        pending = bytearray()
        deadline = time.monotonic() + 600
        while time.monotonic() < deadline:
            chunk = device.read_until(b"\n", size=512)
            pending.extend(chunk)
            if not pending.endswith(b"\n") and len(pending) < 512:
                continue
            match = re.fullmatch(rb"BLINK_CODEX ([0-9a-f]{8}) ([ -~]{1,80})\r?\n", pending)
            if not match:
                pending.clear()
                continue
            token, note = match.groups()
            if relay_dir:
                reply = relay_to_active_thread(relay_dir, token.decode("ascii"), note.decode("ascii"))
            else:
                reply = run_turn("This is a user-submitted note from Blink. Respond in one short sentence. "
                                 "Do not take actions or modify files. Note: " + note.decode("ascii"), confirm_idle)
            device.write(b"codex reply " + token + b" " + reply.encode("ascii") + b"\n")
            expected = b"BLINK_CODEX_ACK " + token
            ack_deadline = time.monotonic() + 3
            while time.monotonic() < ack_deadline:
                if device.read_until(b"\n", size=512).strip() == expected:
                    print("CoreS3 confirmed the reply.", flush=True)
                    return
            raise SystemExit("CoreS3 did not acknowledge the reply. Check the thread before retrying.")
    raise SystemExit("No device submission arrived.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--send", action="store_true", help="Append the status to the paired thread")
    mode.add_argument("--thread-state", action="store_true", help="Check the paired thread without sending")
    mode.add_argument("--listen", action="store_true", help="Relay one typed request and reply")
    parser.add_argument("--confirm-idle", action="store_true",
                        help="Use only after checking the thread is idle when its socket is unavailable")
    parser.add_argument("--relay-dir", type=Path,
                        help="Create a private request/reply directory for the active thread")
    args = parser.parse_args()
    if (args.thread_state or args.listen or args.send) and not THREAD:
        parser.error("Set BLINK_CODEX_THREAD on the paired host.")
    if args.relay_dir and not args.listen:
        parser.error("--relay-dir requires --listen")
    if args.relay_dir:
        args.relay_dir.mkdir(mode=0o700)
    if args.thread_state:
        print(thread_state())
        return
    if not args.port:
        parser.error("--port is required")
    if args.listen:
        return listen(args.port, args.confirm_idle, args.relay_dir)
    report = status(args.port)
    print(report, flush=True)
    if args.send:
        print(run_turn(report + " Acknowledge this status only. Do not change files or take actions.",
                       args.confirm_idle))

if __name__ == "__main__":
    main()
