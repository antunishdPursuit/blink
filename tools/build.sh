#!/usr/bin/env bash
set -euo pipefail
project_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
bash "$project_root/tools/arduino.sh" compile \
  --fqbn m5stack:esp32:m5stack_cores3 \
  --build-path "$project_root/.build/ScanScreen" \
  --warnings all \
  "$project_root/firmware/ScanScreen"
