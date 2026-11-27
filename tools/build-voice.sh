#!/usr/bin/env bash
set -eo pipefail
umask 077

root="$(cd "$(dirname "$0")/.." && pwd)"
sdk="$root/.build/openai-live-esp32"
idf="$root/.build/esp-idf-v5.5.2"
cache="$root/.build/voice-offline"
patch="$root/firmware/VoiceProof/voice-only.patch"

mode="${1:-}"
if [[ $# -gt 1 || ( $# -eq 1 && "$mode" != "--hotspot" && "$mode" != "--update-hotspot" && "$mode" != "--reuse-hotspot" ) ]]; then
    echo "Usage: tools/build-voice.sh [--hotspot | --update-hotspot | --reuse-hotspot]" >&2
    exit 2
fi
if [[ ( "$mode" == "--hotspot" || "$mode" == "--update-hotspot" ) && ! -t 0 ]]; then
    echo "Enter hotspot credentials and the API key from your Mac terminal." >&2
    exit 2
fi

if [[ "$(git -C "$sdk" rev-parse HEAD)" != "6520b96840493c285ecbb7c72cace3b8116b619d" ]]; then
    echo "Use the SDK revision listed in firmware/VoiceProof/README.md." >&2
    exit 1
fi
if git -C "$sdk" apply --check "$patch" 2>/dev/null; then
    if ! git -C "$sdk" diff --quiet HEAD; then
        echo "SDK has tracked changes. Use a clean pinned checkout before applying voice-only.patch." >&2
        exit 1
    fi
    git -C "$sdk" apply "$patch"
fi
if ! git -C "$sdk" diff --binary HEAD | cmp -s - "$patch"; then
    echo "SDK tracked changes do not match firmware/VoiceProof/voice-only.patch." >&2
    exit 1
fi

export IDF_TOOLS_PATH="$root/.build/esp-idf-tools"
source "$idf/export.sh"

mkdir -p "$cache"
printf '%s\n' 'offline-build-placeholder' > "$cache/api-key"
printf '%s\n' '{"networks":[{"ssid":"VoiceProof-compile-only","password":"compile-only-placeholder"}]}' > "$cache/wifi.json"
export LIVE_MODEL=gpt-live-1.1
export VOICE_PROOF_DIR="$root/firmware/VoiceProof"
export LIVE_VOICE_PRIVATE_DIR="$cache/private"
export LIVE_PEER_DEPS_DIR="$cache/vendor/peer"

python "$sdk/tools/prepare_m5stack.py" --cache "$cache" --key-file "$cache/api-key" --wifi-file "$cache/wifi.json"
if [[ -n "$mode" ]]; then
    cache="$root/.build/voice-hotspot"
    export LIVE_VOICE_PRIVATE_DIR="$cache/private"
fi
if [[ "$mode" == "--reuse-hotspot" && ! -s "$LIVE_VOICE_PRIVATE_DIR/live_voice_secrets.h" ]]; then
    echo "No saved hotspot profile. Run tools/build-voice.sh --hotspot first." >&2
    exit 2
fi
if [[ "$mode" == "--hotspot" || "$mode" == "--update-hotspot" ]]; then
    PYTHONPATH="$sdk/tools" python - "$LIVE_VOICE_PRIVATE_DIR" "$mode" <<'PY'
from getpass import GetPassWarning, getpass
from pathlib import Path
import json
import re
import sys
import warnings

from prepare_voice import write_secrets

warnings.simplefilter("error", GetPassWarning)
private = Path(sys.argv[1])
key = None
if sys.argv[2] == "--update-hotspot":
    try:
        settings = (private / "live_voice_secrets.h").read_text()
        match = re.search(r"^static constexpr char LIVE_API_KEY\[\] = (.+);$", settings, re.M)
        if match:
            key = json.loads(match.group(1))
    except (OSError, ValueError):
        pass
    if not isinstance(key, str) or not key:
        sys.exit("No saved API key. Run tools/build-voice.sh --hotspot first.")

with open("/dev/tty") as tty:
    print("Phone hotspot name: ", end="", flush=True)
    ssid = tty.readline().rstrip("\r\n")
password = getpass("Phone hotspot password: ")
if key is None:
    key = getpass("OpenAI project API key: ").strip()
if not 1 <= len(ssid.encode()) <= 32 or not ssid.isprintable():
    sys.exit("The hotspot name must be printable and fit in 1–32 bytes.")
if not 8 <= len(password.encode()) <= 63 or not password.isascii() or not password.isprintable():
    sys.exit("The hotspot password must fit in 8–63 bytes.")
if not key or any(not 33 <= ord(char) <= 126 for char in key):
    sys.exit("Enter the API key on one line.")
write_secrets(private, key, [{"ssid": ssid, "password": password}])
PY
fi
if [[ "${BLINK_OTA_BUILD:-}" == 1 ]]; then
    if [[ "$mode" != "--reuse-hotspot" ]]; then
        echo "OTA provisioning requires --reuse-hotspot." >&2
        exit 2
    fi
    ota="$cache/ota"
    mkdir -p "$ota"
    key="$LIVE_VOICE_PRIVATE_DIR/ota-signing-key.pem"
    if [[ ! -s "$key" ]]; then
        echo "Create the persistent private OTA signing key before building." >&2
        exit 2
    fi
    cat > "$ota/sdkconfig.ota.defaults" <<EOF
CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="$VOICE_PROOF_DIR/ota-partitions.csv"
CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y
CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT=y
CONFIG_SECURE_SIGNED_ON_UPDATE_NO_SECURE_BOOT=y
CONFIG_SECURE_BOOT_BUILD_SIGNED_BINARIES=y
CONFIG_SECURE_BOOT_SIGNING_KEY="$key"
EOF
    idf.py -C "$sdk/examples/m5stack" -B "$ota/build" \
        -D "SDKCONFIG=$ota/sdkconfig" \
        -D "SDKCONFIG_DEFAULTS=$sdk/examples/m5stack/sdkconfig.defaults;$ota/sdkconfig.ota.defaults" build
else
    idf.py -C "$sdk/examples/m5stack" -B "$cache/build" build
fi
