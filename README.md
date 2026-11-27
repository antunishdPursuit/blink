# Blink for CoreS3

Blink is a voice assistant on the M5Stack CoreS3 that gets new skills when you
ask. It sends the request to an AI coding agent on a Mac, which writes, checks,
builds and signs the update. One tap on the device installs it.

<video src="https://github.com/antunishdPursuit/blink-cores3/raw/main/docs/media/blink-demo.mp4" poster="docs/media/blink-demo-poster.jpg" controls width="100%"></video>

**[Watch the demo (1 min 51 s)](https://github.com/antunishdPursuit/blink-cores3/raw/main/docs/media/blink-demo.mp4).** The outdoor scenes
are AI-generated reenactments. The step counter in the video is an example
request; the measured 65 seconds comes from a real update that changed an
animation.

Blink started as Touchless Signal Explorer and now runs a GPT Live voice
assistant on the M5Stack CoreS3 K128.

## Firmware today

The ESP-IDF prototype boots to **Blink** with the mic off. Tap Blink to
talk. Swipe left to open the **Apps** touch grid. Voice stays active
across app changes on the configured hotspot. Tap **Stop** to end the
session and stay in the open app. The onboard camera, touch display, Wi-Fi,
motion sensors, dual mics, and power readings work without sensor modules.

- [VoiceProof firmware and runbook](firmware/VoiceProof/README.md) covers the
  current controls, build, private configuration, upload, and device checks.
- Run `bash tools/build-voice.sh --reuse-hotspot` from this directory to build
  with the saved private settings on the build host. See the runbook for first
  setup. Builds do not flash the device. Verify its USB identity and use the
  runbook before uploading. Uploading replaces the running application.
- The Power view reports battery level, voltage, and charging state. USB
  serial can report runtime status and capture a display screenshot.
