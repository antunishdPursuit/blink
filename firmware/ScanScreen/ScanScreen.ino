#include <M5Unified.h>
#include <WiFi.h>
#include <esp_wifi.h>

// First hardware proof only. Gesture and proximity are not implemented here.
// Results stay in RAM. No credentials, connection, packet capture, or SSID logs.
namespace {
constexpr uint32_t kScanIntervalMs = 8000;
constexpr uint32_t kScanTimeoutMs = 20000;
constexpr int kVisibleRows = 5;
struct Network {
  String name;
  int32_t rssi;
};
Network networks[kVisibleRows];
int shown = 0;
int total = 0;
bool scanning = false;
bool radioReady = false;
uint32_t scanStarted = 0;
uint32_t scanFinished = 0;
const char* status = "Starting radio";

String screenName(const String& raw) {
  if (raw.isEmpty()) return "[hidden]";
  String label;
  // Fixed-width ASCII keeps control characters and long names off the layout.
  const unsigned int limit = raw.length() > 17 ? 16 : raw.length();
  for (unsigned int i = 0; i < limit; ++i) {
    const uint8_t c = static_cast<uint8_t>(raw[i]);
    label += (c >= 32 && c <= 126) ? static_cast<char>(c) : '?';
  }
  if (raw.length() > 17) label += '~';
  return label;
}

void render() {
  auto& display = M5.Display;
  display.fillScreen(TFT_BLACK);
  display.setTextColor(TFT_WHITE, TFT_BLACK);
  display.setTextSize(2);
  display.setCursor(8, 8);
  display.print("Signal Explorer");
  display.setTextSize(1);
  display.setCursor(8, 32);
  display.printf("2.4 GHz Wi-Fi | %d found | %s", total, status);
  display.drawFastHLine(8, 46, 304, TFT_DARKGREY);
  display.setTextSize(2);
  for (int i = 0; i < shown; ++i) {
    display.setCursor(8, 58 + i * 27);
    display.print(screenName(networks[i].name));
    display.setCursor(238, 58 + i * 27);
    display.printf("%4ld", static_cast<long>(networks[i].rssi));
  }
  if (!shown) {
    display.setCursor(8, 74);
    display.print(scanning ? "Listening..." : "No scan results");
  }
  display.setTextSize(1);
  display.setCursor(8, 205);
  display.print("RSSI in dBm; not router distance");
  display.setCursor(8, 220);
  display.print("SCAN PROOF | hand controls pending");
}

void clearResults() {
  for (auto& network : networks) network.name = "";
  shown = 0;
  total = 0;
}

void startScan() {
  // async=true, show_hidden=false, passive=true; scan all supported channels.
  const int16_t result = WiFi.scanNetworks(true, false, true, 300);
  if (result == WIFI_SCAN_FAILED) {
    clearResults();
    status = "Scan failed";
    scanFinished = millis();
    Serial.println("Scan could not start; retry in 8 seconds.");
  } else {
    scanning = true;
    scanStarted = millis();
    status = "Scanning";
  }
  render();
}

void finishScan(int16_t count) {
  clearResults();
  if (count >= 0) {
    total = count;
    // Keep the strongest five; do not rely on the driver's result ordering.
    for (int i = 0; i < count; ++i) {
      const int32_t rssi = WiFi.RSSI(i);
      int position = 0;
      while (position < shown && networks[position].rssi >= rssi) ++position;
      if (position >= kVisibleRows) continue;
      if (shown < kVisibleRows) ++shown;
      for (int j = shown - 1; j > position; --j) networks[j] = networks[j - 1];
      networks[position] = {WiFi.SSID(i), rssi};
    }
    status = total ? "Fresh" : "None found";
    Serial.printf("Scan complete: %d networks; %d displayed.\n", total, shown);
  } else {
    status = "Scan failed";
    Serial.println("Scan failed; retry in 8 seconds.");
  }
  WiFi.scanDelete();
  scanning = false;
  scanFinished = millis();
  render();
}
}  // namespace

void setup() {
  auto cfg = M5.config();
  cfg.serial_baudrate = 115200;
  cfg.internal_mic = false;
  cfg.internal_spk = false;
  cfg.internal_imu = false;
  cfg.internal_rtc = false;
  M5.begin(cfg);
  M5.Display.setRotation(1);
  M5.Display.setBrightness(100);
  render();
  WiFi.persistent(false);
  radioReady = WiFi.mode(WIFI_STA);
  if (radioReady) {
    radioReady = esp_wifi_set_storage(WIFI_STORAGE_RAM) == ESP_OK;
    WiFi.setAutoReconnect(false);
    WiFi.disconnect(false, false);  // Preserve any firmware's stored credentials.
  }
  if (!radioReady) {
    status = "Radio error";
    Serial.println("Radio initialization failed. Restart the board to retry.");
    render();
    return;
  }
  startScan();
}

void loop() {
  M5.update();
  if (radioReady && scanning) {
    const int16_t result = WiFi.scanComplete();
    if (result != WIFI_SCAN_RUNNING) {
      finishScan(result);
    } else if (static_cast<uint32_t>(millis() - scanStarted) >= kScanTimeoutMs) {
      esp_wifi_scan_stop();
      finishScan(WIFI_SCAN_FAILED);
    }
  } else if (radioReady && static_cast<uint32_t>(millis() - scanFinished) >= kScanIntervalMs) {
    startScan();
  }
  delay(10);
}
