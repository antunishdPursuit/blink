#include <M5Unified.h>
#include "LTR5XX.h"

// Isolated LTR553 proof. No Wi-Fi or gesture input. Values are not centimeters.
LTR5XX proximity;
bool ready = false;

void setup() {
  auto cfg = M5.config();
  cfg.serial_baudrate = 115200;
  cfg.internal_mic = false;
  cfg.internal_spk = false;
  cfg.internal_imu = false;
  cfg.internal_rtc = false;
  M5.begin(cfg);
  M5.Display.setRotation(1);
  M5.Display.setTextSize(2);
  M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
  M5.Display.setCursor(8, 8);
  M5.Display.print("Proximity test");
  Ltr5xx_Init_Basic_Para params = LTR5XX_BASE_PARA_CONFIG_DEFAULT;
  params.ps_led_pulse_freq = LTR5XX_LED_PULSE_FREQ_40KHZ;
  params.ps_measurement_rate = LTR5XX_PS_MEASUREMENT_RATE_50MS;
  ready = proximity.begin(&params) && proximity.setPsMode(LTR5XX_PS_ACTIVE_MODE);
  M5.Display.setCursor(8, 40);
  M5.Display.print(ready ? "LTR553 ready" : "LTR553 init failed");
  M5.Display.setTextSize(1);
  M5.Display.setCursor(8, 190);
  M5.Display.print("Move hand near lower front sensor, then away.");
  M5.Display.setCursor(8, 210);
  M5.Display.print("Raw proximity only; not distance in cm.");
}

void loop() {
  M5.update();
  if (ready) {
    uint8_t data[2] = {};
    const bool ok = M5.In_I2C.readRegister(0x23, 0x8D, data, 2, 100000);
    const uint16_t raw = ((data[1] & 0x07) << 8) | data[0];
    M5.Display.fillRect(8, 80, 304, 40, TFT_BLACK);
    M5.Display.setTextSize(3);
    M5.Display.setCursor(8, 80);
    if (ok) {
      M5.Display.printf("Raw: %u", raw);
      Serial.printf("Proximity raw: %u\n", raw);
    } else {
      M5.Display.print("Read error");
      Serial.println("Proximity read error");
    }
  }
  delay(200);
}
