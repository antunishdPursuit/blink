# Blink and Signal Explorer on CoreS3

This runbook describes the Blink home and Apps firmware. See the
[Blink PRD](../../BLINK_PRD.md) for the voice-first redesign.

This ESP-IDF build combines GPT-Live-1.1 with the Wi-Fi and GPS views on
the CoreS3 K128. The
[OpenAI ESP32 example](https://github.com/openai/openai-live-esp32/tree/6520b96840493c285ecbb7c72cace3b8116b619d/examples/m5stack)
was designed for CoreS3 LITE. Verify touch, microphone, and speaker on this
K128. Camera preview stays local. Web search and automatic API preconnection
are disabled.
The device accepts a fixed list of voice actions. It can open a registered
view, play a Blink animation, or perform an app action listed below.
It uses OpenAI Responses delegation to select an action. When asked what is
on the screen, Blink reads a description of the current app, its status,
and its controls. The description excludes photos, network identifiers,
GPS coordinates, captions, and saved notes.

Blink opens first. Swipe left to open **Apps** and see the tools. Swipe right
or tap **Back** in Apps to return to Blink. Inside a tool, **Back** returns
to whichever page opened it.

Tap the full-size Blink on the home screen or the small Blink in a tool to
start voice. Switching apps leaves the session open. Tap **Stop** to end
the session and stay in the open app.
While Live is active, tap **Mute** to keep the session open and send
silence in place of microphone audio. Tap **Unmute** to speak again.
The speaker volume is a separate control.
At boot, the crossed-out mic and **Tap Blink to talk** indicate that the
mic is off. Potted Sprout blinks and briefly sways its leaves on the home
screen. After five seconds without activity, it slides left and returns to
center once. A touch, returning
home, or ending a voice session starts a new idle interval. A pulse appears
around Blink while Live connects. Potted Sprout perks up its leaves while
listening. The speaker DMA playback level drives the mouth and leaf motion.
Say `Blink, jump` or `Blink, roll` in an active session to play a motion.
A spoken app request opens the same view as the corresponding touch tile.
This build starts at 0% speaker volume. Say `Volume up` during Live to
restore audible output. This does not change microphone input.

Say `Look up my portfolio` during Live to open the **Portfolio** result.
The CoreS3 checks the site's crawl rules and tries the approved agent page
and `llms.txt` before the homepage description. The screen shows the excerpt
and the exact source URL. Only a fixed status reaches Live. Blink keeps the
page text on the device and does not follow page links or redirects. The
reader uses the saved hotspot and requires internet access. No Mac process
participates in the request.

With Live active, USB `live portfolio-test` runs the same reader in the
tool worker. It reports HTTP status, lookup duration, bytes read, internal
heap and worker stack headroom. Compare audio drop counters using `live status`
before and after. Stop Live before using `live screenshot`.

For other public questions, say `Search the web for …`. Web Search sends
just the question to hosted search. It shows a short answer and a source
you can tap to scan with a phone. The separate portfolio lookup still
checks its agent endpoints directly. Use `live search-test` to run the
fixed Yankees lookup over USB with Live off, and `live web-source` to
check the citation view.

The USB command `live memory` reports free heap, the Blink bitmap size in
PSRAM, rendered frame counts, and bitmap drawing time. The drawing time
excludes the LCD transfer. Compare two readings to count frames over a
fixed interval.

Wi-Fi includes **Retry** and **Setup**. Setup accepts one alternate
2.4 GHz network. It saves the profile after the board gets an IP address.
Enter the password on the device. The current board stores it in local,
unencrypted NVS. It does not log the password.

Use `tools/export-blink-events.py --port PORT` to read the device's bounded
numeric event log and verify its checksum. Kinds 0 through 3 are boot, Wi-Fi,
Live, and audio. Use `tools/record-blink-screen.py --port PORT --frames 10 OUTPUT`
for a timed PNG sequence. Add `--video` to encode an MP4 with ffmpeg.
Use the ESP-IDF Python environment for these tools. `PORT` is the CoreS3
serial device and `OUTPUT` is a new local directory.

With Live off, open **Conversation**, then **Codex**. Run
`tools/blink-codex.py --port PORT --listen` in the ESP-IDF Python environment
on the Mac. Type a short note on Blink and tap **Send**. The bridge processes
one request and waits for the device to acknowledge the reply. Use
`--confirm-idle` only after verifying this project thread is idle if the
desktop control socket is unavailable. After a timeout, check the thread
before sending again.

With Live off, open **Apps**, tap **Conversation**, and tap **Memo**.
Tap **Record** to start a local clip. The audio stays in RAM.
Tap **Stop** or leave the Memo screen to finish early.
Blink stops after ten seconds. Tap **Play** to listen locally. A new
recording replaces the previous clip, and rebooting clears it.

To export the clip as a WAV, run
`python tools/export-blink-memo.py --port <CoreS3-port> memo.wav` on the Mac
with the project's ESP-IDF Python environment active. Replace
`<CoreS3-port>` with the device's USB serial path. Use a new output filename.

On the Potted Sprout build, the live shutter check in step 5 remains
pending. The idle animation check uses USB and leaves voice off.

The phone hotspot is the sole saved Wi-Fi connection. The **Wi-Fi** view
passively scans when voice is idle and displays the strongest results with
RSSI. A left or right swipe above the U127 Gesture Unit on red Port A moves
the highlight. Move a hand close to the built-in proximity sensor to show
channel and RSSI for the selected result, then move it away to hide the
details. Tap a row to select it and toggle details without the sensors.
RSSI measures signal strength. Nearby scan identifiers stay on the device.
The Wi-Fi page also shows the name of the connected hotspot. Ask `What
Wi-Fi are we connected to?` to let Blink read that hotspot name. Scanned
network names and the hotspot password stay on the device.
The **GPS** view displays fix status and satellite counts. It never displays
or shares coordinates.
The **Gestures** card opens a live monitor for the U127 on Port A. It shows
the last detected gesture and the event count since opening the screen.
Left, right, up, down, forward, backward, clockwise, counterclockwise, and
wave each have a tile. The detected tile stays highlighted until the next
event. Multiple direction flags are shown as mixed. The sensor's Wave flag
takes priority and stays on screen for about a second.
The **Apps** grid includes Wi-Fi, Camera, Dual Mic, Power, Motion,
SD Card, Touch, I²C, Gallery, GPS, Gestures, and Conversation.
While voice is active, Dual Mic shows both levels
from the same audio stream. GPT-Live continues to receive mono audio.
With voice off, tap **Test** to start a local meter.
Motion shows accelerometer, gyro, and raw magnetometer readings.
SD Card lists files without modifying or formatting the card.
**Camera** opens a local preview. Say `Take a photo` while Camera is
open or tap **Take photo**. A three-second on-screen countdown runs
while voice remains active. **Cancel** ends the countdown before the shutter.
On a spoken shutter request, Blink confirms
the result only after a still frame is captured. Say **Open the photo**
to show the latest still again in **Gallery**, or **Save the photo to SD**
to write a BMP.
Reopening the last photo uses the local RAM copy for the current power cycle.
Ask `What's in my last photo?` to send one JPEG of the latest captured still
to the OpenAI API for analysis. In Gallery, ask `What's in this image?` to
analyze the selected image. Just opening Gallery or asking what is on the
screen keeps the image local.

**Gallery** includes the launcher layouts, Blink options, Blink poses,
and the latest camera capture in memory. The sample assets are packed as
304 × 108 RGB565. Gallery uses no microSD reads or background I/O task.
Tap the most recent capture's thumbnail, or ask Blink to show the photo it
took, to see the original-size 320 × 240 frame. **Back** returns to the
Gallery strip. The Camera preview and captured frame use the same light
neighborhood filter to reduce grain without changing frame dimensions.

| Example voice request | On-device action |
| --- | --- |
| Open Apps or Go back to Blink | Switch between the two home views |
| Open Power, Motion, GPS, or another named app | Open the live on-device view |
| Open Gestures or Open the gesture app | Show what the U127 detects |
| What's on this screen? | Describe the current app and available controls without changing the screen |
| Scan Wi-Fi | Open the screen and queue a fresh passive scan until voice ends |
| What Wi-Fi are we connected to? | Read the name of the currently connected hotspot |
| Open Camera, then Take a photo | Open a local preview, count down, and capture while voice stays open |
| Open the photo or Save the photo to SD | Review the last photo or write a new BMP to microSD |
| What's in my last photo? | Send the latest captured still for analysis without taking another photo |
| What's in this image? | Send the selected Gallery image for analysis |
| Remember this note or What did you remember? | Save one selected text note or recall recent notes |
| Test the microphones | Show the local two-channel meter while voice stays open |
| Brighten the screen or Dim the screen | Set the backlight to a readable preset |
| Volume up or Volume down | Raise or lower Blink's speaker volume |
| Refresh SD Card, Scan I2C, or Clear the drawing | Run the corresponding local action |

Leaving the local microphone meter page stops the standalone meter.
Blink remains connected across app switches and silence until you tap it
again or the connection fails. Open voice time is billed even during silence.
Notes are saved only on request. The assistant sends note text to the
voice service when you explicitly recall it. The firmware does not save
voice recordings or transcripts.

## Build

Install CMake, Ninja, and Python 3.12. From the project root, set up the
project-local SDK and ESP-IDF once.

```bash
git clone --no-checkout --depth 1 \
  https://github.com/openai/openai-live-esp32.git .build/openai-live-esp32
git -C .build/openai-live-esp32 fetch --depth 1 \
  https://github.com/openai/openai-live-esp32.git 6520b96840493c285ecbb7c72cace3b8116b619d
git -C .build/openai-live-esp32 checkout --detach FETCH_HEAD
git clone --depth 1 --branch v5.5.2 --recurse-submodules --shallow-submodules \
  https://github.com/espressif/esp-idf.git .build/esp-idf-v5.5.2
export IDF_TOOLS_PATH="$PWD/.build/esp-idf-tools"
.build/esp-idf-v5.5.2/install.sh esp32s3
```

The install command uses the first `python3` on PATH. Use Python 3.12 for
both setup and build. ESP-IDF's v5.5 constraints installed component manager
2.5.2, the version the example expects.

Run `tools/build-voice.sh` to compile with placeholders. The binary is in
`.build/voice-offline/build/`. Keep this binary off the board for the live test.
Run `tools/build-voice.sh --reuse-hotspot` to rebuild with the saved private
hotspot and API settings.
The build verifies that tracked edits in the pinned SDK match the saved
`voice-only.patch`. Unrelated edits in that checkout stop the build.
The placeholder build succeeded on November 19, 2026. The 2.0 MiB image
contains the GPT-Live-1.1 model ID. Audio on K128 remains untested.
The hotspot-configured build also compiled. The CoreS3's full 16 MiB flash
was backed up privately before upload. The bootloader, partition table,
and application writes verified, and esptool reported a reset.
After the hotspot name was corrected, the updated application flashed
with hash verification. USB status confirmed the CoreS3 joined the iPhone
hotspot and acquired an IP address. A live session became active. The user
saw captions for their own speech, and USB status showed bidirectional audio
packets and playback samples. An audible assistant reply and on-screen
session stop remain to be verified.

The user confirmed that the CoreS3 booted with USB disconnected after
turning on the DinBase battery switch next to the DC jack. They also
reported testing voice again on battery power through the iPhone hotspot.
Reply audio and session-stop behavior were not separately documented.

The two-view launcher with shared mic levels compiled and was uploaded
with hash verification. USB confirmed **Blink Launcher** active, the
hotspot connected, and the voice session off after startup. Spoken app
commands, display animation, camera capture, and the diagnostic hardware
still need on-device checks in this build.

The App Stack update removed the camera countdown audio task after an
earlier shutter request caused a FreeRTOS stack overflow and reset.
The updated app flashed with hash verification. The next on-device test
logged preview, an accepted shutter request, voice shutdown, the visible
3–2–1 countdown, and `Photo captured`, without a reset. The camera worker
reported 3,336 bytes of stack headroom. Free internal RAM was 77,067 bytes
after startup and 67,543 bytes after capture. The lowest internal free heap
reported after that test was 15,887 bytes.

The next build added continuous voice, microSD photo saving, and opt-in
text notes. It flashed with hash verification and rejoined the hotspot
with voice off. The on-device spoken shutter reported tool success in
3.49 seconds after receiving the request. The camera logged a captured
still, and the USB status showed voice still active afterward.

The next update added Gallery with three embedded mockups and changed
the camera's waiting label to **Ready to take photo**. It logs when the
shutter instruction reaches the board, separately from the countdown.
The physical microSD checks returned `sdmmc_card_init failed` with
`0x107` (timeout) and `0x106` (operation unsupported) before filesystem
access. Gallery opened on the CoreS3 with voice off. The mockups can be
browsed without a card. Writing and reading back a photo on a physical
card remain open.

After the user inserted a card, USB diagnostics still reported
`ESP_ERR_NOT_SUPPORTED` during SD card initialization. Driving chip
select high before power-up, allowing a 60 ms settling interval, and
holding the data input high while idle did not clear the error. macOS
listed no external physical disk with the card inside the CoreS3.

The screen description and touchless Wi-Fi build compiled and flashed on
November 19, 2026. USB checks reported the App Stack and the correct built-in
Gallery sample, then a Wi-Fi result list with five rows. The user moved a
hand toward and away from the CoreS3, and the device reported details shown
and hidden for the selected row. The first build could not initialize the
connected Gesture Unit. The live spoken screen description and photo
inspection require a separate check over the hotspot.

The follow-up accepted a spoken screen-description request and sent a text
result. The reviewed build flashed with hash verification, rejoined the
hotspot, and opened Wi-Fi through the `gesture` shortcut. GPS reported
`Searching for satellites`, which indicates valid receiver data without a
fix. The U127 initialized with the sensor's STOP/START read sequence. USB
then recorded both left and right swipes moving the selected Wi-Fi row.
Independent review found that USB voice start could race the touchscreen
microphone test. Both paths now use the same display lock.
On the reviewed build, a spoken Gallery request encoded the selected
304 × 108 sample as a 4,315-byte JPEG and the client confirmed delivery to
the voice session. Spoken volume commands changed the speaker level while
voice stayed active. The user confirmed the hotspot-name reply after testing
the Wi-Fi screen and returning to the launcher.

The dedicated Gestures screen built and flashed with hash verification.
USB confirmed that Wi-Fi still opened with scan results, then Gestures
opened with the U127 ready and zero events. A live check registered Left,
Right, Up, Down, Forward, Backward, Counterclockwise, and Wave on the new
screen. The follow-up flashed successfully and gave the native Wave flag
priority. The board registered Clockwise and reported Wave as the current
item after the user's retry.

The closeout build reduced redundant Wi-Fi label updates and gesture tile
redraws. It also clears pending gesture flags before accepting a detection
when the Gestures screen is reopened. The ESP32-S3 build, pinned patch check,
four SDK host tests, and focused gesture and Wi-Fi checks passed. After the
verified upload, the user confirmed Wave. USB checks found Wi-Fi scan results,
confirmed Gestures reopened at zero detections, and left the CoreS3 on App
Stack with the voice session off and the hotspot connected.

## USB provisioning for wireless updates

The signed provisioning build is installed on the verified CoreS3.
It booted to Blink with Live off and accepted the Mac's paired HTTPS
status response over Tailscale Funnel. USB triggered the probe and read
its result. The HTTPS request went over the CoreS3's Wi-Fi. In the
unplug test, the Mac sent a paired response on that connection after
the USB port disappeared. This showed that removing USB did not prevent
the Mac from sending its reply. A fresh request initiated after removal
and its on-device outcome were outside this check.

Run the signed build on the Mac with the existing private Wi-Fi and Live
configuration. Keep the OTA signing key in the private build directory and
retain it for subsequent releases. The build leaves secure boot eFuses
untouched.

```bash
BLINK_OTA_BUILD=1 bash tools/build-voice.sh --reuse-hotspot
```

The provisioning build writes the bootloader, partition table, factory app
and initial OTA metadata. Its partition table leaves the existing NVS and
PHY storage at their original offsets. Keep the pre-provisioning bootloader,
table and app for USB recovery. Verify the CoreS3 identity before writing
anything. Verify the signed binary with `espsecure verify_signature --version 2`
and the public signing key. Future releases use only the signed app binary.

With the original paired firmware, the Codex screen displays the spoken draft and asks for
**Approve**. Approval queues the text to the Blink Codex thread. The Mac
must stay awake and the thread must be reachable. The host serves only a
privately staged signed app supplied with `--firmware`. Staging happens
separately from queueing. With Live stopped, tap **Check for updates** once.
Blink displays the result until the next manual check. If the Mac has a
different release, **Install update** appears. Blink compares the downloaded
image with the build reported by the Mac, then checks its signature before
switching slots. It confirms the new boot after its display, Live
configuration and USB diagnostics initialize.

The local endpoint tests verified authenticated downloads and rejected
approval replays using a simulated Codex queue. The Funnel test verified
the Mac's exact TLS certificate over the public relay. Unpaired access
was denied. The status-only service rejected both firmware downloads and
Codex approvals. The temporary listener and service were stopped after
the test. The Tailscale account setting and Blink's private CA pairing
remain available for the next test. Renew the server certificate under
that CA for the same hostname without rebuilding Blink.

The unplugged voice and firmware trial passed. Blink drafted the request,
the owner tapped Approve, and the Mac queued the approved change in the
Blink project Codex thread. Earlier attempts reached the Mac but the test
endpoint rejected the draft wording. Blink displayed those rejections as
a connection error.

The Mac built and verified the signed release for the one approved change.
A paired download sent the entire image over Funnel with USB absent. After
the install, Photo Booth showed Blink booted and the Codex screen displayed
the new hint, `Ready for a draft.` The temporary service and route were
stopped. The prototype still uses separate Mac-side build and staging steps.
Failure recovery and automatic rollback remain to be tested.

Set `BLINK_CODEX_THREAD` in the Mac host's environment before using the
Codex relay. To enable the fixed-site reader, place a
`blink_web_reader_private.h` header defining `BLINK_WEB_READER_ORIGIN`
as an HTTPS origin in the build's private configuration directory.

The automatic release build sends explicitly requested voice changes from a
paired Blink without an Approve tap. Start the paired Mac host with
`--automatic-release` in place of `--firmware`. Keep the Mac awake, the
Blink project thread reachable, and the paired TLS relay online. Codex
receives a job-specific command to build and stage the app after its checks
pass. The host verifies the signature and slot size before the app becomes
available. A failed or expired job cannot serve a release for that job.

Open Codex with Live stopped to see queued work and the release result.
Blink checks for a result only while a submitted job is pending, and
**Check for updates** remains available for a manual check. Tap
**Install update** when the signed app is ready. Devices running the
previous firmware still use their **Approve** button.

## Live test

1. On the phone, enable a 2.4 GHz personal hotspot. On an iPhone, use
   [Maximize Compatibility](https://support.apple.com/en-us/119837).
2. In your Mac terminal, run `tools/build-voice.sh --hotspot` and enter the
   phone hotspot details and an OpenAI test project key privately. The
   password and key prompts hide input. The SDK embeds both credentials in
   the local build and flashed firmware. Keep the generated files private,
   and revoke the test key after the bench test.
   To correct Wi-Fi settings, run `tools/build-voice.sh --update-hotspot`.
   Enter the hotspot name with the exact capitalization. This keeps the
   saved test project key and rebuilds the image.
3. Verify the K128 USB port and save a private flash backup before uploading.
   This firmware replaces the installed CoreS3 app and partition layout.
   The Signal Explorer Arduino build can restore the Wi-Fi and GPS app.
4. Check that the CoreS3 boots into Blink with the mic off. Swipe left to
   **Apps**, then right to return. Swipe left and open Camera and Dual Mic
   by touch. In Dual Mic, tap **Test** and speak to check both bars.
5. Tap Blink and check for the listening pose. Say `Open Camera` and
   confirm the local preview, then say `Take a photo`. Check for the
   countdown, a confirmed still, and a voice session that remains active.
   Use `live status` and `live memory` before and after the shutter to
   record voice activity, minimum free internal heap, and free PSRAM.
   Check that the device stays up and report the camera worker's remaining
   stack when you leave Camera.
   Ask `What's on this screen?`, then tap **Stop** and verify the preview
   or still stays open. Check that Back returns to Blink. Repeat with
   `Open Dual Mic` and verify the explanation describes both bars.
   Microphone audio is sent to
   the OpenAI API during a voice session.
6. Check voice navigation to Wi-Fi and GPS, a spoken reply, and the Blink
   animations. Say `Volume down` and confirm the next spoken reply is
   quieter. Tap Blink again to end the session.
7. With voice active, open **Gallery** and ask `What's on this screen?`.
   Advance to another sample by touch and ask again. The description should
   identify the new sample and leave Gallery on the same page. Open **Camera**
   and repeat. The description should report the preview or capture status.
8. Capture a still of an object you want to share. Ask `What's in my last
   photo?` and check that Blink describes the object in that still. Asking to
   open the photo should show it locally. Choose a built-in Gallery sample and
   ask `What's in this image?`; Blink should describe that sample instead.
9. Tap Blink to stop voice, then open **Wi-Fi** and wait for permitted demo results.
   Make one smooth swipe each way over the U127 on red Port A. Check that
   the highlight moves once per swipe. Hold your hand close to the front of
   the CoreS3 to see channel and RSSI, then withdraw it to hide the details.
10. Confirm the Wi-Fi header shows your hotspot. Tap Blink and ask `What Wi-Fi
    are we connected to?`. It should name the hotspot the CoreS3 has joined.
11. Open **Gestures** from Apps or say `Open Gestures`. Check that the
    event count starts at zero and the sensor reports ready. Try a wave, then
    a left swipe. Each detected name and tile should update on the screen.

Use the following commands for step 3. Replace the example port with the
verified CoreS3 port. Save the backup outside any shared directory.

```bash
port=/dev/cu.usbmodemYOUR_CORES3_PORT
export IDF_TOOLS_PATH="$PWD/.build/esp-idf-tools"
source .build/esp-idf-v5.5.2/export.sh
umask 077
mkdir -p .build/voice-hotspot/private
python -m esptool --chip esp32s3 --port "$port" read_flash 0 0x1000000 \
  .build/voice-hotspot/private/cores3-before-voice.bin &&
(
  cd .build/voice-hotspot/build
  python -m esptool --chip esp32s3 --port "$port" --baud 460800 \
    --before default_reset --after hard_reset write_flash @flash_args
)
```

See the [GPT-Live-1.1 model documentation](https://developers.openai.com/api/docs/models/gpt-live-1.1).
