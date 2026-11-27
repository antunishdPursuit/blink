#include <M5Unified.h>
#include <WiFi.h>
#include <esp_wifi.h>

// Combined Wi-Fi and satellite proof. Touch switches views.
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
bool satelliteView = false;
uint32_t lastGpsPaint = 0;
HardwareSerial gpsUart(2);
char gpsLine[128];
size_t gpsLength = 0;
bool collectingGps = false;
bool gpsBytesSeen = false;
bool gpsStatusSeen = false;
uint32_t lastGpsStatus = 0;
unsigned satellites = 0;
unsigned fixQuality = 0;

struct InViewReport {
  const char* name;
  unsigned count = 0;
  uint32_t receivedAt = 0;
  bool seen = false;
};
InViewReport inView[] = {{"GPS"}, {"GLONASS"}, {"Galileo"},
                         {"BeiDou"}, {"QZSS"}, {"Mixed"}};

int talkerIndex(const char* line) {
  if (strncmp(line, "GP", 2) == 0) return 0;
  if (strncmp(line, "GL", 2) == 0) return 1;
  if (strncmp(line, "GA", 2) == 0) return 2;
  if (strncmp(line, "GB", 2) == 0 || strncmp(line, "BD", 2) == 0) return 3;
  if (strncmp(line, "GQ", 2) == 0) return 4;
  if (strncmp(line, "GN", 2) == 0) return 5;
  return -1;
}

bool readField(const char* line, unsigned index, unsigned& value) {
  const char* field = line;
  for (unsigned i = 0; i < index; ++i) {
    field = strchr(field, ',');
    if (!field) return false;
    ++field;
  }
  if (!isdigit(static_cast<unsigned char>(*field))) return false;
  char* end = nullptr;
  const unsigned long parsed = strtoul(field, &end, 10);
  if ((*end != ',' && *end != '\0') || parsed > 99) return false;
  value = parsed;
  return true;
}

void parseGpsStatus(char* line) {
  if (strlen(line) < 10) return;
  const bool gga = strncmp(line + 2, "GGA,", 4) == 0;
  const bool gsv = strncmp(line + 2, "GSV,", 4) == 0;
  if (!gga && !gsv) return;
  char* checksum = strchr(line, '*');
  if (!checksum || strlen(checksum + 1) != 2 ||
      !isxdigit(static_cast<unsigned char>(checksum[1])) ||
      !isxdigit(static_cast<unsigned char>(checksum[2]))) return;
  uint8_t expected = 0;
  for (const char* p = line; p < checksum; ++p) expected ^= *p;
  if (expected != strtoul(checksum + 1, nullptr, 16)) return;
  *checksum = '\0';

  if (gsv) {
    // This count repeats in every fragment. Keep the latest fresh report per
    // talker. Never sum fragments, signal bands, or mixed and per-system counts.
    const int index = talkerIndex(line);
    unsigned visible = 0;
    if (index >= 0 && readField(line, 3, visible)) {
      auto& report = inView[index];
      report.count = visible;
      report.receivedAt = millis();
      report.seen = true;
    }
    return;
  }
  unsigned quality = 0;
  unsigned used = 0;
  if (!readField(line, 6, quality) || !readField(line, 7, used)) return;
  fixQuality = quality;
  satellites = used;
  lastGpsStatus = millis();
  gpsStatusSeen = true;
}

void readGps() {
  for (unsigned i = 0; i < 256 && gpsUart.available(); ++i) {
    const char c = static_cast<char>(gpsUart.read());
    gpsBytesSeen = true;
    if (c == '$') {
      collectingGps = true;
      gpsLength = 0;
    } else if (collectingGps && c == '\n') {
      gpsLine[gpsLength] = '\0';
      parseGpsStatus(gpsLine);
      memset(gpsLine, 0, gpsLength);
      collectingGps = false;
    } else if (collectingGps && c != '\r') {
      if (gpsLength < sizeof(gpsLine) - 1) gpsLine[gpsLength++] = c;
      else collectingGps = false;
    }
  }
}

int tabTop() { return M5.Display.height() - 30; }

void drawTabs() {
  auto& display = M5.Display;
  display.fillRect(0, tabTop(), display.width(), 30, TFT_DARKGREY);
  display.setTextSize(2);
  display.setTextColor(satelliteView ? TFT_WHITE : TFT_GREEN, TFT_DARKGREY);
  display.setCursor(display.width() / 4 - 30, tabTop() + 8);
  display.print("Wi-Fi");
  display.setTextColor(satelliteView ? TFT_GREEN : TFT_WHITE, TFT_DARKGREY);
  display.setCursor(3 * display.width() / 4 - 18, tabTop() + 8);
  display.print("GPS");
  display.setTextColor(TFT_WHITE, TFT_BLACK);
}

void drawGpsStatus() {
  auto& display = M5.Display;
  const bool fresh = gpsStatusSeen && millis() - lastGpsStatus < 5000;
  const bool fix = fresh && fixQuality >= 1 && fixQuality <= 5 && satellites > 0;
  display.fillRect(0, 51, display.width(), 145, TFT_BLACK);
  display.setTextSize(2);
  display.setCursor(8, 58);
  display.print(fresh ? (fix ? "Satellite fix" : "Searching") :
                (gpsStatusSeen ? "Data stale" :
                (gpsBytesSeen ? "Decoding UART" : "No UART data")));
  display.setTextSize(2);
  display.setCursor(8, 88);
  if (fresh) display.printf("Satellites used: %u", satellites);
  else display.print("Satellites used: --");
  display.setTextSize(1);
  display.setCursor(8, 115);
  display.print("Satellites in view (by system)");
  for (size_t i = 0; i < sizeof(inView) / sizeof(inView[0]); ++i) {
    const auto& report = inView[i];
    display.setCursor(8 + (i % 2) * (display.width() / 2), 135 + (i / 2) * 20);
    display.setTextSize(1);
    if (report.seen && millis() - report.receivedAt < 15000) {
      display.printf("%s: %u", report.name, report.count);
    } else {
      display.printf("%s: --", report.name);
    }
  }
  display.setCursor(8, 194);
  display.print("-- means no recent report");
  lastGpsPaint = millis();
}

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
  if (satelliteView) {
    display.setTextSize(1);
    display.setCursor(8, 32);
    display.print("GPS / navigation satellites");
    display.drawFastHLine(8, 46, 304, TFT_DARKGREY);
    drawGpsStatus();
    drawTabs();
    return;
  }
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
  display.setCursor(8, 198);
  display.print("RSSI in dBm; not router distance");
  drawTabs();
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
  if (!satelliteView) render();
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
  if (!satelliteView) render();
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
  // Port C: module TX reaches CoreS3 GPIO 18. The sketch sends no GPS commands.
  gpsUart.setRxBufferSize(2048);
  gpsUart.begin(115200, SERIAL_8N1, 18, 17);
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
  readGps();
  const auto touch = M5.Touch.getDetail();
  if (touch.wasPressed() && touch.y >= tabTop() && touch.y < M5.Display.height() &&
      touch.x >= 0 && touch.x < M5.Display.width()) {
    const bool nextView = touch.x >= M5.Display.width() / 2;
    if (nextView != satelliteView) {
      satelliteView = nextView;
      render();
    }
  }
  if (satelliteView && millis() - lastGpsPaint >= 1000) drawGpsStatus();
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
