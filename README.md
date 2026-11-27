# Blink

Blink is a voice assistant that lives on an M5Stack CoreS3, a pocket-sized computer with a 2-inch touch screen. You talk to it, it opens its own apps, and when you ask for something it cannot do yet, it sends the request to an AI coding agent on a Mac and offers the finished update for install.

## Demo

https://github.com/user-attachments/assets/9bbcaa76-1f51-4b71-be06-f9a0d4a4b55f

The outdoor scenes are AI-generated reenactments. The step counter is an example request. The 65 seconds was measured on a real update that changed an animation. The video file is also in [docs/media](docs/media/blink-demo.mp4).

## Why Blink exists

A small device usually does what its firmware did on the day it was flashed. Changing it means a laptop, a cable and a build. Blink tests a different loop: ask for the change out loud, away from the desk, and let an AI coding agent do the build while you keep walking.

## What it does

- Starts a voice conversation when you tap Blink, the potted sprout on the home screen.
- Opens its apps by voice: Camera, Gallery, Wi-Fi, Motion, Power, Dual Mic and others.
- Takes photos with the onboard camera and keeps them in a gallery.
- Scans nearby Wi-Fi networks.
- Shows motion, battery, storage, touch and microphone readings.
- Reads a website the way an AI agent does: `robots.txt` first, then `/agent`, then `/llms.txt`, then the front page. It shows the summary and the exact source address on screen.
- Sends a spoken change request to an AI coding agent (Codex) on a paired Mac.
- Installs a signed update over Wi-Fi after one tap.

## How the self-update works

1. You ask Blink for a change. Blink shows the request as a draft on its Codex screen.
2. Blink sends the request to a Codex thread on the Mac over a paired, encrypted link. The device can be on a phone hotspot while the Mac stays at home.
3. Codex changes the firmware, runs the checks, builds the app and signs it for that one device.
4. Blink shows **Update ready**. You tap **Install update**.
5. Blink downloads the update, checks the signature, switches to the new version and restarts.

In the recorded test on 27 November 2026, Blink showed **Update ready** 65 seconds after the request.

## Technology

- M5Stack CoreS3 (ESP32-S3) with its built-in touch screen, camera, two microphones, speaker and motion sensor
- ESP-IDF firmware in C++, with LVGL for the screen
- GPT Live for voice, based on the [OpenAI ESP32 example](https://github.com/openai/openai-live-esp32)
- Codex as the coding agent, with Python tools on the Mac for the update host
- Signed over-the-air updates with two app slots

## Build

Requires macOS, a CoreS3 and a USB data cable.

```bash
bash tools/build-voice.sh
```

This compiles the firmware with placeholder settings. It does not flash the device. The [firmware runbook](firmware/VoiceProof/README.md) covers private settings, the hotspot, uploading and the device checks.

## Repository layout

- `firmware/VoiceProof/`: the Blink firmware and its runbook.
- `firmware/SignalExplorer/`, `firmware/ScanScreen/`: the Wi-Fi and GPS sketches the project started from.
- `firmware/GestureTest/`, `firmware/ProximityTest/`, `firmware/StickIRTest/`: early sensor tests.
- `tools/`: build scripts, the Mac update host, the Codex bridge and USB export tools.

## Known limits

- Installing always needs a tap on the device. Blink does not update itself unattended.
- Updates are signed for one paired device. This is not a public release channel.
- The Mac update host and its link must be running for a request to go through.
- The step counter in the demo is not in this firmware.
- Rollback, microSD saving and battery runtime are not verified.

## Credits

- Voice base: [openai-live-esp32](https://github.com/openai/openai-live-esp32)
- Hardware and libraries: [M5Stack](https://docs.m5stack.com/en/core/CoreS3)
- Demo video: voices and clips made with ElevenLabs, edited with HyperFrames
