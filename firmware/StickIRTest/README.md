# StickS3 infrared proof

This sketch targets the boxed StickS3 K150. It counts received infrared pulse
bursts on its screen and over USB serial. The front button also sends a
short 38 kHz test pattern through the onboard emitter. The pattern carries
no remote-control command. The self-test recognizes that specific pattern.

The [M5Stack receiver example](https://docs.m5stack.com/en/arduino/m5sticks3/ir_nec)
uses the RMT peripheral on GPIO 42 and disables the speaker amplifier. The
[StickS3 guide](https://docs.m5stack.com/en/core/StickS3) describes receiver
power through EXT_5V. Use only USB power during this proof. Leave the Grove and
HAT ports empty and disconnect any external power source before uploading.

1. Connect the StickS3 using a USB data cable. Identify its serial port before
   uploading. Disconnect the CoreS3 first if the ports are hard to distinguish.
2. Upload this sketch to the StickS3. This replaces its current application.
3. Aim a remote you control directly at the receiver from more than 30 cm away.
   Watch the count with the remote idle, then press one button three times with
   a pause between presses. Look for a change after each press and stability
   while idle.

Build from the project root:

```sh
bash tools/arduino.sh compile --fqbn m5stack:esp32:m5stack_sticks3 \
  --build-path "$PWD/.build/StickIRTest" --warnings all firmware/StickIRTest
```

Upload after identifying the StickS3 port. Replace the example port with the
actual path:

```sh
bash tools/arduino.sh upload --fqbn m5stack:esp32:m5stack_sticks3 \
  --port /dev/cu.usbmodemYOUR_PORT --input-dir .build/StickIRTest firmware/StickIRTest
```

## Without a remote

1. Aim the infrared end of the StickS3 at white paper about 30 cm away.
2. Press the front button once. **Self-test seen** means the receiver detected
   the test pattern. **No test return** means that attempt was inconclusive.
   Try changing the paper angle or distance. A second infrared emitter gives
   an independent reception test.
3. The **Bursts** counter tracks external signals while the self-test is idle.

## Build-session evidence

The initial receiver displayed **Receiver error**. The fix uses the vendor
example's 1 µs minimum pulse and 20 ms maximum pulse. The fix flashed with
hash verification, and the user reported **Aim remote here** and **Bursts: 0**.
That confirms startup. The next build with the button self-test compiled for
M5StickS3 and flashed with hash verification. The user reported
**Self-test seen** with the StickS3 close to white paper. That confirms the
receiver detected the onboard emitter's test pattern. Exact distance and
reception from a separate transmitter remain unverified.
