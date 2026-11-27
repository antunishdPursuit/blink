# CoreS3 signal explorer

One sketch combines the existing passive 2.4 GHz Wi-Fi scan and a GPS v1.1
satellite status view. Tap Wi-Fi or GPS at the bottom to switch. Wi-Fi shows
RSSI on the device. GPS shows the receiver link state, satellite fix status,
and the number of satellites used. The sketch discards coordinates and does
not log raw GPS sentences. The gesture and proximity tests remain available
as separate sketches for later control integration.

1. Turn the CoreS3 off and disconnect USB before wiring the GPS v1.1 (U032-V11).
2. Plug the GPS unit into blue Port C using its supplied four-wire cable.
3. Reconnect USB and identify the CoreS3 serial port. The StickS3 targets a
   separate infrared sketch.
4. Upload the combined sketch, which replaces the current app. Tap both tabs.
   Check for the permitted Wi-Fi network and a GPS status that advances from
   No UART data to Searching or Satellite fix. A clear view of the sky can
   help a receiver acquire satellites. If the data stops, check that status
   becomes stale rather than displaying the old fix.

The [GPS v1.1 specification](https://docs.m5stack.com/en/unit/Unit_GPS_v1.1#specifications)
lists 115200 baud and NMEA 0183. The [CoreS3 pin map](https://docs.m5stack.com/en/core/CoreS3#hy20-4p)
maps Port C to RX GPIO 18 and TX GPIO 17.

Compile from the project root:

```sh
bash tools/arduino.sh compile --fqbn m5stack:esp32:m5stack_cores3 \
  --build-path "$PWD/.build/SignalExplorer" --warnings all firmware/SignalExplorer
```

Upload after identifying the CoreS3 port. Replace the example port with its
actual path:

```sh
bash tools/arduino.sh upload --fqbn m5stack:esp32:m5stack_cores3 \
  --port /dev/cu.usbmodemYOUR_PORT --input-dir .build/SignalExplorer firmware/SignalExplorer
```

November 19, 2026: compiled for M5CoreS3 with 1,116,407 bytes of program
storage and 48,552 bytes of global memory. The GGA parser passed host checks
for fix, no fix, bad checksum, and truncated input. Upload and physical GPS
reception are pending.

The CoreS3 upload passed flash hash verification and reset. On-screen tab
switching and live satellite reception are still pending. The scan sketch
listens for access points; joining a hotspot would require a voice-enabled
build. The requested voice option would use the user's 2.4 GHz hotspot.
The [experimental Live SDK](https://github.com/openai/openai-live-esp32#choose-a-device)
targets CoreS3 LITE for its M5Stack example. Adapting it to K128 requires an
ESP-IDF build and board-specific audio verification. Keep hotspot credentials
and API keys out of the project and out of chat.

Physical check via Photo Booth confirmed the GPS tab opened and displayed
Searching with 0 satellites used. That verifies reception of valid receiver
status messages. A satellite fix remains unverified. The GPS tab label wraps
at the edge of the display in the flashed orientation.

The in-view diagnostic adds the latest valid GSV count per system. It keeps
GGA's satellites-used count separate. A zero is an explicit receiver reading.
Two dashes mean no valid report for that system in the last 15 seconds. Mixed
is the receiver's GN report, when available. Counts are not summed across
systems, signal bands, or fragments. Host fixtures covered a no-fix GGA,
multi-fragment GSV, a valid zero, invalid checksum, and an empty count.

The revised firmware compiled for M5CoreS3 and uploaded with flash hash
verification. The new counts await an on-device check in the GPS tab.

On the revised GPS screen the user observed explicit zero counts for all
listed individual systems and two dashes for Mixed. This confirms current
GSV reports were received at the indoor test position. No satellites in view
or fix were confirmed there. A clear-sky reception test remains open.
