# Isolated U127 gesture proof

Uses DFRobot_PAJ7620U2 1.0.1, as used by the M5Stack example:
https://github.com/m5stack/M5Stack/blob/master/examples/Unit/GESTURE_PAJ7620U2/GESTURE_PAJ7620U2.ino

Port A wiring is documented at https://docs.m5stack.com/en/unit/Unit_Gesture.
CoreS3 Port A uses SDA GPIO 2 and SCL GPIO 1. The four-pin cable carries ground,
5V, SDA and SCL. Do not connect the unit to Port B or C.

1. Finish the proximity test and record its readings first.
2. Disconnect USB and power the board off (the DinBase can keep it powered).
3. Connect the verified U127 to the red Port A with its supplied four-wire cable.
4. Reconnect USB. Upload this test only after checking the current serial port.
5. Swipe over the unit at about 5–15 cm. Check both left and right repeatedly.
   Record the physical orientation and any reversed labels or missed events.

Compile from the project root:

```sh
bash tools/arduino.sh compile --fqbn m5stack:esp32:m5stack_cores3 \
  --build-path "$PWD/.build/GestureTest" --warnings all firmware/GestureTest
```

Uploading replaces the current application. Other proof sources and compiled
images remain saved in their separate directories.

```sh
bash tools/arduino.sh upload --fqbn m5stack:esp32:m5stack_cores3 \
  --port /dev/cu.usbmodem101 --input-dir .build/GestureTest firmware/GestureTest
```

November 19, 2026: latest diagnostic compile passed, 566,411 bytes flash and
27,464 bytes RAM.
Uploaded November 19 after the user confirmed U127 on red Port A. Written-data
hash verified and board reset. Initial run reported `Init error: -1`. A
diagnostic update and restart reported Wire begin success, port power enabled,
probe ACK at 0x73, correct part ID 30240 (0x7620), and Ready. Serial then
reported Left, Right, Up, Down and other gesture events. Exact cause of the
initial failure is unresolved; it is not claimed fixed by a known software
change. Controlled left/right repeatability and orientation remain pending. This sketch has no Wi-Fi or LTR553 code.
No network-selection mapping is implemented. Forward/backward gesture events
are not treated as a measurement of proximity.

The user observed missed swipes, mixed wave labels, and apparent Left/Right
responses with the sensing area empty. The screen holds the last event, so an
unchanged event count does not indicate a new detection. Check for count changes
in a hands-off interval before measuring swipe repeatability. In the pinned
DFRobot driver, `WaveSlowlyLeftRight` labels combined left and right flags, and
`WaveSlowlyDisorder` labels an otherwise unrecognized combination. These labels
can appear in high-rate mode. Gesture reliability remains unverified.

A 36-second local Photo Booth retake showed hand passes and the display in
one shot. Sampled display frames rose from 143 to 148 events and showed Left,
Right, and WaveSlowlyUpDown. The observed sequence did not produce one clean
event per intended swipe. Sampled frames do not establish the cause of every
event. Keep swipe selection separate until repeatability is verified.

The updated diagnostic boots to Idle with both counters at zero. A plain Left
or Right increments Swipes and displays the direction in large type for 700 ms
before returning to Idle. Other classifications increment Other and appear in
the serial log. The 700 ms is a display timer. The sketch keeps polling during
that interval. It also logs the duration of calls that return an event.

The installed DFRobot 1.0.1 driver still pauses for 1000 ms on a Wave and 200 ms
on Forward or Backward in high-rate mode. These delays are separate from the
display timer. The vendor example polls continuously and does not require a
hand-over-sensor reset. For repeatability, place the sensor flat, keep an open
palm about 10 cm above the window, move across at a steady height, then move
clear between passes. Check 10 seconds hands clear and three swipes each way.
If one pass still produces several events, inspect the serial timing before
choosing a filter or replacing the blocking poll.

On the updated firmware the camera preview showed Idle with Swipes and Other
both at zero. A guided six-pass attempt logged Left, Right, Left, Left, Left,
Left, with Other at zero. Each event read took 2 ms. This measures the driver
call only. Because the physical direction of each pass was not synchronized
with the serial log, the directional mapping and accuracy remain unverified.

In separate runs, three intended left swipes yielded Left, Left, Right, Left.
After working on the hand approach and exit, a longer run included nine
consecutive Left events (22 Left and 4 Right across that run). Three intended
right swipes yielded four Right events and no new Other events. The Right
readings were at least 1500 ms apart, so a short cooldown alone would not remove
that extra event. Direction generally matched in the isolated right run, but
one event per intended swipe remains unverified.

A recorded speed comparison showed Swipes rise from 83 to 89 and Other from
6 to 7. Matching serial counters identified four Right, two Left, and one
Anti-Clockwise classification during the recording. Each returned event took
2 ms to read. Several hand motions were blurred or partly clipped, so the
video and log do not establish a per-speed hit rate or cause of each event.

The display keeps `Last swipe` visible after the large status returns to Idle.
It starts at `None` on boot and changes on a Left or Right event. Use it with
both counters when comparing single smooth and fast passes.

The Last swipe revision compiled and flashed with hash verification. Photo Booth
showed Idle with `Last swipe: Right` still visible. In a separate trial, one
smooth right pass advanced Swipes from 4 to 5. The immediately following fast
right pass produced no serial event before the monitor was closed. This is one
comparison, so a reliable swipe speed range remains unverified.
