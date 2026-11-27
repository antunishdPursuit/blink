#include <M5Unified.h>
#include <Wire.h>
#include <DFRobot_PAJ7620U2.h>

// Isolated U127 proof on CoreS3 Port A: SDA=2, SCL=1.
// No Wi-Fi or built-in proximity reads in this sketch.
DFRobot_PAJ7620U2 gestureSensor(&Wire);
bool ready = false;
uint32_t lastAttempt = 0;
constexpr uint32_t kLabelHoldMs = 700;
uint32_t events = 0;
uint32_t otherEvents = 0;
uint32_t lastSwipe = 0;
bool swipeVisible = false;
const char* lastSwipeLabel = "None";

void showStatus(const char* label, uint8_t size = 4) {
  M5.Display.fillRect(0, 48, M5.Display.width(), 136, TFT_BLACK);
  M5.Display.setCursor(8, 60);
  M5.Display.setTextSize(size);
  M5.Display.print(label);
  M5.Display.setTextSize(3);
  M5.Display.setCursor(8, 110);
  M5.Display.printf("Last swipe: %s", lastSwipeLabel);
  M5.Display.setTextSize(2);
  M5.Display.setCursor(8, 143);
  M5.Display.printf("Swipes: %lu", static_cast<unsigned long>(events));
  M5.Display.setCursor(8, 166);
  M5.Display.printf("Other: %lu", static_cast<unsigned long>(otherEvents));
}

void setup() {
  auto cfg = M5.config();
  cfg.serial_baudrate = 115200;
  cfg.internal_mic = false;
  cfg.internal_spk = false;
  cfg.internal_imu = false;
  cfg.internal_rtc = false;
  M5.begin(cfg);
  M5.Display.setRotation(0);
  M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
  M5.Display.setTextSize(2);
  M5.Display.setCursor(8, 8);
  M5.Display.print("Gesture test: U127");
  M5.Display.setCursor(8, 192);
  M5.Display.print("Open palm 5-15 cm above");
  M5.Display.setCursor(8, 215);
  M5.Display.print("Swipe sideways, then clear");
  const bool wireReady = Wire.begin(2, 1, 100000);
  Serial.printf("Wire begin: %s; Port power enabled: %s\n",
                wireReady ? "yes" : "no", M5.Power.getExtOutput() ? "yes" : "no");
  showStatus("Starting", 3);
  lastAttempt = millis() - 2000;
}

void loop() {
  M5.update();
  if (!ready) {
    if (static_cast<uint32_t>(millis() - lastAttempt) < 2000) {
      delay(10);
      return;
    }
    lastAttempt = millis();
    Wire.beginTransmission(0x73);
    const uint8_t busResult = Wire.endTransmission();
    Serial.printf("Sensor 0x73 probe: %u; Port power enabled: %s\n",
                  busResult, M5.Power.getExtOutput() ? "yes" : "no");
    const int result = gestureSensor.begin();
    ready = result == 0;
    if (ready) {
      gestureSensor.setGestureHighRate(true);
      showStatus("Idle");
      Serial.println("Ready: idle");
    } else {
      char error[24];
      snprintf(error, sizeof(error), "Init error: %d", result);
      showStatus(error, 2);
      Serial.println(error);
    }
  } else {
    const uint32_t readStarted = millis();
    const auto gesture = gestureSensor.getGesture();
    const uint32_t now = millis();
    if (gesture != DFRobot_PAJ7620U2::eGestureNone) {
      const bool left = gesture == DFRobot_PAJ7620U2::eGestureLeft;
      const bool right = gesture == DFRobot_PAJ7620U2::eGestureRight;
      if (left || right) {
        ++events;
        lastSwipe = now;
        lastSwipeLabel = left ? "Left" : "Right";
        swipeVisible = true;
      } else {
        ++otherEvents;
      }
      const String description = gestureSensor.gestureDescription(gesture);
      Serial.printf("%lu ms: %s (read %lu ms; Swipes %lu; Other %lu)\n",
                    static_cast<unsigned long>(now), description.c_str(),
                    static_cast<unsigned long>(now - readStarted),
                    static_cast<unsigned long>(events),
                    static_cast<unsigned long>(otherEvents));
      showStatus(swipeVisible ? lastSwipeLabel : "Idle");
    }
    if (swipeVisible && static_cast<uint32_t>(now - lastSwipe) >= kLabelHoldMs) {
      swipeVisible = false;
      showStatus("Idle");
    }
  }
  delay(10);
}
