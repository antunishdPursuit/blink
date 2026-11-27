# Isolated proximity proof

Uses the built-in CoreS3 LTR553. Leave external units disconnected. No radio
or gesture code is included. Readings are raw proximity, not centimeters.

`LTR5XX.cpp` and `LTR5XX.h` are unchanged vendor files from the archive linked
by https://docs.m5stack.com/en/arduino/m5cores3/ltr553, downloaded November 19,
2026: https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1205/LTR5XX.zip

Archive SHA-256: `c6c84b421b7f98780affd7fd9bdc7fb42c64a68dd599e96fc532179b7b01d1d3`.

Initialization follows the official example. The sketch reads the two proximity
registers through M5Unified with a checked I2C result and masks the 11-bit value.
A read failure is displayed as an error instead of a proximity value.

Compile from the project root:

```sh
bash tools/arduino.sh compile --fqbn m5stack:esp32:m5stack_cores3 \
  --build-path "$PWD/.build/ProximityTest" --warnings all firmware/ProximityTest
```

Uploading replaces the running scan proof. Its source and compiled image remain
in `firmware/ScanScreen` and `.build/ScanScreen` for restoration.

```sh
bash tools/arduino.sh upload --fqbn m5stack:esp32:m5stack_cores3 \
  --port /dev/cu.usbmodem101 --input-dir .build/ProximityTest firmware/ProximityTest
```

Verify repeated hand-away and hand-near readings before choosing thresholds.
No near/far threshold is assumed yet. Sensor behavior remains unverified until
the physical test is observed.

November 19, 2026: compile passed (550,207 bytes flash, 26,080 bytes RAM).
Upload passed with hash verification. Serial readings ranged from 0 to 148
during the observed session. The user confirmed readings increase as a hand approaches directly in front
and change back as it moves away, with useful range estimated at about 2 cm.
Side movements did not produce a response. This confirms a short-range
proximity response, not swipe recognition. Exact hand-away/near values and
thresholds have not been selected.
