#!/usr/bin/env python3
"""Pair the Mac's private Blink test endpoint on the iPhone hotspot."""
import ipaddress
import json
from pathlib import Path
import secrets
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent
PRIVATE = ROOT / ".build/voice-hotspot/private"


def main():
    ip = ipaddress.IPv4Address(subprocess.check_output(
        ["/usr/sbin/ipconfig", "getifaddr", "en0"], text=True).strip())
    router = subprocess.check_output(
        ["/usr/sbin/ipconfig", "getoption", "en0", "router"], text=True).strip()
    if router != "172.20.10.1" or ip not in ipaddress.ip_network("172.20.10.0/28"):
        raise SystemExit("Join the iPhone Personal Hotspot on the Mac before pairing.")

    PRIVATE.mkdir(parents=True, exist_ok=True, mode=0o700)
    pairing = Path(tempfile.mkdtemp(prefix="hotspot-host-", dir=PRIVATE))
    cert = pairing / "host.pem"
    key = pairing / "host-key.pem"
    token = pairing / "pairing-token"
    subprocess.run(
        ["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "30",
         "-subj", "/CN=Blink prototype host", "-addext", f"subjectAltName=IP:{ip}",
         "-keyout", str(key), "-out", str(cert)],
        check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
    )
    key.chmod(0o600)
    value = secrets.token_urlsafe(32)
    token.write_text(value + "\n")
    token.chmod(0o600)
    header = pairing / "blink_update_host_private.h"
    header.write_text(
        "#pragma once\n"
        f"constexpr char BLINK_HOST_STATUS_URL[] = {json.dumps(f'https://{ip}:8443/status')};\n"
        f"constexpr char BLINK_HOST_AUTH[] = {json.dumps('Bearer ' + value)};\n"
        f"constexpr char BLINK_HOST_CERT[] = {json.dumps(cert.read_text())};\n"
    )
    header.chmod(0o600)
    (pairing / "bind-ip").write_text(str(ip) + "\n")
    header.replace(PRIVATE / header.name)
    (PRIVATE / "active-hotspot-host").write_text(str(pairing) + "\n")
    print("Private hotspot pairing prepared. No service or firmware was changed.")


if __name__ == "__main__":
    main()
