#!/usr/bin/env bash
set -euo pipefail
project_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cli="$project_root/tools/arduino.sh"
index='https://static-cdn.m5stack.com/resource/arduino/package_m5stack_index.json'
bash "$cli" core update-index --additional-urls "$index"
bash "$cli" core install m5stack:esp32@3.3.10 --additional-urls "$index"
bash "$cli" lib update-index
bash "$cli" lib install M5Unified@0.3.0 M5GFX@0.3.0 DFRobot_PAJ7620U2@1.0.1
bash "$cli" board details --fqbn m5stack:esp32:m5stack_cores3
bash "$cli" lib list
