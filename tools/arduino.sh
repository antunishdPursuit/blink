#!/usr/bin/env bash
set -euo pipefail
project_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
if ! command -v arduino-cli >/dev/null 2>&1; then
  echo 'Missing arduino-cli. Install it with: brew install arduino-cli' >&2
  exit 127
fi
# Do not modify the user's Arduino configuration, board packages, or libraries.
export ARDUINO_DIRECTORIES_DATA="$project_root/.arduino/data"
export ARDUINO_DIRECTORIES_DOWNLOADS="$project_root/.arduino/downloads"
export ARDUINO_DIRECTORIES_USER="$project_root/.arduino/sketchbook"
exec arduino-cli "$@"
