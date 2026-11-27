#include "ExplorerApps.hpp"

#include "Board.hpp"
#include "LiveFonts.h"
#include "TouchlessInput.hpp"
#include "driver/uart.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_wifi.h"

#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace explorer_apps {
namespace {
constexpr int kWidth = 304;
constexpr int kHeight = 114;
constexpr int kRows = 5;
constexpr int kNameLimit = 20;
constexpr int kWifiLineHeight = 21;
constexpr uint32_t kText = 0xE5E9EB;
constexpr uint32_t kMuted = 0xA2B1B7;
constexpr uint32_t kAccent = 0x3CD9F0;
constexpr uint32_t kSelected = 0x18303F;
constexpr char kTag[] = "ExplorerWiFi";
constexpr int64_t kRefreshUs = 8000000;
constexpr int64_t kConnectionRefreshUs = 750000;
constexpr int64_t kScanTimeoutUs = 12000000;
constexpr int64_t kScanDrainUs = 400000;
constexpr uart_port_t kGpsUart = UART_NUM_2;

App current = App::Voice;
lv_obj_t *wifi_page, *gps_page, *wifi_status, *wifi_details, *wifi_connection;
lv_obj_t *gps_status, *gps_used;
lv_obj_t *wifi_setup, *setup_ssid, *setup_password, *setup_keyboard,
    *setup_submit, *setup_message;
bool awaiting_wifi_setup = false;
lv_obj_t *wifi_rows[kRows], *wifi_names[kRows], *wifi_rssi[kRows];
char shown_hotspot[board::WifiSsidCapacity]{};
int64_t next_connection_refresh_us = 0;

struct Network {
  char name[kNameLimit + 1];
  uint8_t bssid[6];  // Match the selected AP across local scans only.
  int rssi;
  unsigned channel;
};
Network networks[kRows]{};
uint16_t shown = 0;
uint16_t found = 0;
bool wifi_rows_dirty = true;
const char* scan_status = "Waiting for radio";
int64_t next_scan_us = 0;
int64_t scan_deadline_us = 0;
int64_t drain_until_us = 0;
bool scan_events_ready = false;
std::atomic<bool> scanning{false};
enum class ScanOutcome { Pending, Success, Failure };
std::atomic<ScanOutcome> scan_outcome{ScanOutcome::Pending};
int selected = 0;
bool hand_near = false;
bool tapped_details = false;
bool wait_for_far = false;
int drawn_selection = -1;
bool drawn_details = false;

struct SatelliteReport {
  const char* name;
  int count = -1;
  int64_t received_at_us = 0;
  lv_obj_t* label = nullptr;
};
SatelliteReport in_view[] = {
    {"GPS"}, {"GLONASS"}, {"Galileo"}, {"BeiDou"}, {"QZSS"}, {"Mixed"},
};
bool gps_ready = false;
bool gps_bytes_seen = false;
bool collecting_gps = false;
char gps_line[128]{};
size_t gps_length = 0;
int64_t last_gps_report_us = -1;
unsigned fix_quality = 0;
unsigned satellites_used = 0;

lv_obj_t* page(lv_obj_t* parent, int y = 80, int height = kHeight) {
  auto* obj = lv_obj_create(parent);
  lv_obj_remove_style_all(obj);
  lv_obj_set_pos(obj, 8, y);
  lv_obj_set_size(obj, kWidth, height);
  lv_obj_set_scrollable(obj, false);
  lv_obj_set_clickable(obj, false);
  lv_obj_set_hidden(obj, true);
  return obj;
}

lv_obj_t* label(lv_obj_t* parent, int x, int y, int width, uint32_t color,
                const char* initial = "") {
  auto* obj = lv_label_create(parent);
  lv_obj_set_pos(obj, x, y);
  lv_obj_set_width(obj, width);
  lv_obj_set_style_text_font(obj, &live_font_16, 0);
  lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
  lv_label_set_long_mode(obj, LV_LABEL_LONG_CLIP);
  lv_label_set_text(obj, initial);
  return obj;
}

void text(lv_obj_t* obj, const char* value) {
  if (std::strcmp(lv_label_get_text(obj), value) != 0) {
    lv_label_set_text(obj, value);
  }
}

lv_obj_t* setup_button(lv_obj_t* parent, int x, int y, int w,
                       const char* title, lv_event_cb_t callback) {
  auto* button = lv_button_create(parent);
  lv_obj_set_pos(button, x, y);
  lv_obj_set_size(button, w, 25);
  auto* caption = label(button, 0, 0, w, kText, title);
  lv_obj_set_style_text_align(caption, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_center(caption);
  lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, nullptr);
  return button;
}

void close_wifi_setup(lv_event_t* = nullptr) {
  if (!wifi_setup) return;
  lv_obj_delete(wifi_setup);
  wifi_setup = nullptr;
}

void submit_wifi_setup(lv_event_t*) {
  if (awaiting_wifi_setup || board::wifi_setup_pending()) return;
  const char* ssid = lv_textarea_get_text(setup_ssid);
  const char* password = lv_textarea_get_text(setup_password);
  const auto pass_length = std::strlen(password);
  if (!*ssid || (pass_length && pass_length < 8)) {
    text(setup_message, "Enter name and 8+ password chars");
    return;
  }
  if (!board::wifi_setup_submit(ssid, password)) {
    text(setup_message, "Use printable text with Live off");
    return;
  }
  lv_textarea_set_text(setup_password, "");
  awaiting_wifi_setup = true;
  lv_obj_add_state(setup_submit, LV_STATE_DISABLED);
  lv_obj_add_state(setup_ssid, LV_STATE_DISABLED);
  lv_obj_add_state(setup_password, LV_STATE_DISABLED);
  lv_obj_set_hidden(setup_keyboard, true);
  text(setup_message, board::wifi_setup_status());
}

lv_obj_t* setup_field(lv_obj_t* form, int y, const char* hint, unsigned limit,
                     bool masked) {
  auto* field = lv_textarea_create(form);
  lv_obj_set_pos(field, 8, y);
  lv_obj_set_size(field, 224, 30);
  lv_obj_set_style_text_font(field, &live_font_16, LV_PART_MAIN);
  lv_obj_set_style_pad_ver(field, 2, LV_PART_MAIN);
  lv_textarea_set_one_line(field, true);
  lv_textarea_set_max_length(field, limit);
  lv_textarea_set_password_mode(field, masked);
  if (masked) lv_textarea_set_password_show_time(field, 0);
  lv_textarea_set_placeholder_text(field, hint);
  lv_obj_add_event_cb(field, [](lv_event_t* event) {
    lv_keyboard_set_textarea(setup_keyboard, lv_event_get_target_obj(event));
  }, LV_EVENT_CLICKED, nullptr);
  return field;
}

void open_wifi_setup(lv_event_t*) {
  if (wifi_setup) return;
  wifi_setup = lv_obj_create(lv_layer_top());
  lv_obj_set_size(wifi_setup, LV_PCT(100), LV_PCT(100));
  lv_obj_set_style_pad_all(wifi_setup, 0, 0);
  lv_obj_set_style_radius(wifi_setup, 0, 0);
  lv_obj_set_style_bg_color(wifi_setup, lv_color_hex(kSelected), 0);
  lv_obj_set_style_bg_opa(wifi_setup, LV_OPA_COVER, 0);
  lv_obj_set_scrollable(wifi_setup, false);
  label(wifi_setup, 8, 5, 220, kText, "Wi-Fi setup");
  setup_button(wifi_setup, 242, 4, 70, "Close", close_wifi_setup);
  setup_ssid = setup_field(wifi_setup, 31, "2.4 GHz network name", 32, false);
  setup_password = setup_field(wifi_setup, 64, "Password (blank if open)", 63, true);
  setup_message = label(wifi_setup, 8, 97, 304, kText);
  setup_submit = setup_button(wifi_setup, 241, 65, 71, "Join", submit_wifi_setup);
  setup_keyboard = lv_keyboard_create(wifi_setup);
  lv_obj_set_size(setup_keyboard, LV_PCT(100), 119);
  lv_obj_align(setup_keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_keyboard_set_textarea(setup_keyboard, setup_ssid);
  lv_obj_add_event_cb(setup_keyboard, submit_wifi_setup, LV_EVENT_READY, nullptr);
  lv_obj_add_event_cb(setup_keyboard, close_wifi_setup, LV_EVENT_CANCEL, nullptr);
  awaiting_wifi_setup = board::wifi_setup_pending();
  if (awaiting_wifi_setup) {
    lv_obj_add_state(setup_submit, LV_STATE_DISABLED);
    lv_obj_add_state(setup_ssid, LV_STATE_DISABLED);
    lv_obj_add_state(setup_password, LV_STATE_DISABLED);
    lv_obj_set_hidden(setup_keyboard, true);
    text(setup_message, board::wifi_setup_status());
  }
}

void refresh_wifi_setup() {
  if (!wifi_setup || !awaiting_wifi_setup) return;
  text(setup_message, board::wifi_setup_status());
  if (board::wifi_setup_pending()) return;
  awaiting_wifi_setup = false;
  lv_obj_remove_state(setup_submit, LV_STATE_DISABLED);
  lv_obj_remove_state(setup_ssid, LV_STATE_DISABLED);
  lv_obj_remove_state(setup_password, LV_STATE_DISABLED);
  lv_obj_set_hidden(setup_keyboard, false);
}

void on_scan_done(void*, esp_event_base_t, int32_t, void* data) {
  if (!scanning.load()) return;
  const auto* result = static_cast<const wifi_event_sta_scan_done_t*>(data);
  scan_outcome.store(result && result->status == 0
                         ? ScanOutcome::Success
                         : ScanOutcome::Failure);
}

void release_scan(int64_t now_us, int64_t delay_us = kRefreshUs) {
  scanning.store(false);
  drain_until_us = 0;
  next_scan_us = now_us + delay_us;
  board::wifi_end_explorer_scan();
}

void start_scan(int64_t now_us) {
  if (!scan_events_ready || !board::wifi_begin_explorer_scan()) return;

  wifi_scan_config_t config{};
  config.scan_type = WIFI_SCAN_TYPE_PASSIVE;
  config.scan_time.passive = 200;
  config.show_hidden = false;
  scan_outcome.store(ScanOutcome::Pending);
  scanning.store(true);
  const esp_err_t result = esp_wifi_scan_start(&config, false);
  if (result != ESP_OK) {
    scan_status = result == ESP_ERR_WIFI_STATE ? "Waiting for radio" : "Scan failed";
    release_scan(now_us, 1000000);
    return;
  }
  scan_status = "Scanning";
  scan_deadline_us = now_us + kScanTimeoutUs;
}

void network_name(char* name, const uint8_t* ssid) {
  size_t i = 0;
  for (; i < kNameLimit && ssid[i] != 0; ++i) {
    const uint8_t c = ssid[i];
    name[i] = (c >= 32 && c <= 126) ? static_cast<char>(c) : '?';
  }
  if (!i) {
    std::strcpy(name, "[hidden]");
    return;
  }
  if (i == kNameLimit && ssid[i] != 0) name[i - 1] = '~';
  name[i] = '\0';
}

void poll_scan(int64_t now_us) {
  const ScanOutcome outcome = scan_outcome.load();
  if (drain_until_us != 0) {
    // Stopping a scan can enqueue its completion. Hold the lease until the
    // callback has drained, or a short deadline if the driver emits none.
    if (outcome != ScanOutcome::Pending || now_us >= drain_until_us) {
      esp_wifi_clear_ap_list();
      release_scan(now_us);
    }
    return;
  }
  if (outcome != ScanOutcome::Pending) {
    wifi_ap_record_t best[kRows]{};
    uint16_t count = kRows;
    const bool had_selection = shown > 0;
    const Network previous = networks[selected];
    int next_selection = -1;
    found = 0;
    shown = 0;
    if (outcome == ScanOutcome::Success &&
        esp_wifi_scan_get_ap_num(&found) == ESP_OK &&
        esp_wifi_scan_get_ap_records(&count, best) == ESP_OK) {
      // ESP-IDF returns strongest RSSI first.
      for (uint16_t i = 0; i < count; ++i) {
        network_name(networks[i].name, best[i].ssid);
        std::memcpy(networks[i].bssid, best[i].bssid, sizeof(networks[i].bssid));
        if (had_selection && std::memcmp(previous.bssid, networks[i].bssid,
                                         sizeof(previous.bssid)) == 0)
          next_selection = i;
        networks[i].rssi = best[i].rssi;
        networks[i].channel = best[i].primary;
      }
      shown = count;
      scan_status = found ? "2.4 GHz Wi-Fi" : "No signals found";
    } else {
      esp_wifi_clear_ap_list();
      scan_status = "Scan failed";
    }
    selected = next_selection >= 0 ? next_selection : 0;
    if (had_selection && next_selection < 0) {
      tapped_details = false;
      wait_for_far = hand_near;
    }
    wifi_rows_dirty = true;
    release_scan(now_us);
    return;
  }
  if (now_us >= scan_deadline_us) {
    esp_wifi_scan_stop();
    drain_until_us = now_us + kScanDrainUs;
    found = shown = 0;
    selected = 0;
    tapped_details = false;
    wait_for_far = hand_near;
    scan_status = "Scan timed out";
    wifi_rows_dirty = true;
  }
}

void tap_result(lv_event_t* event) {
  const auto index = static_cast<lv_obj_t**>(lv_event_get_user_data(event)) - wifi_rows;
  const int row = static_cast<int>(index);
  if (row >= shown) return;
  tapped_details = selected != row || !tapped_details;
  selected = row;
}

void update_wifi_input() {
  const auto input = touchless_input::read();
  if (input.near != hand_near) tapped_details = false;
  hand_near = input.near;
  if (!hand_near) wait_for_far = false;

  if (shown > 1 && input.swipe != 0) {
    selected = (selected + shown + input.swipe) % shown;
    tapped_details = false;
    wait_for_far = false;
  }
}

bool details_visible() {
  return shown > 0 && (tapped_details || (hand_near && !wait_for_far));
}

void update_wifi_connection(int64_t now_us) {
  if (now_us < next_connection_refresh_us) return;
  next_connection_refresh_us = now_us + kConnectionRefreshUs;
  char hotspot[board::WifiSsidCapacity];
  const bool connected = board::wifi_connected_hotspot(hotspot);
  if (connected && std::strcmp(shown_hotspot, hotspot) == 0) return;
  std::strcpy(shown_hotspot, hotspot);
  char label_text[sizeof("Connected: ") + sizeof(hotspot)];
  std::snprintf(label_text, sizeof(label_text), "Connected: %s", hotspot);
  text(wifi_connection, connected ? label_text : board::wifi_phase());
}

void draw_wifi(bool voice_busy) {
  char value[64];
  const char* status = voice_busy ? "Scan paused" :
                       board::wifi_setup_pending() ? "Setup in progress" : scan_status;
  if (found && !voice_busy && !scanning.load()) {
    std::snprintf(value, sizeof(value), "%s | %u found", status,
                  static_cast<unsigned>(found));
    text(wifi_status, value);
  } else {
    text(wifi_status, status);
  }
  const int selection = shown > 0 ? selected : -1;
  if (wifi_rows_dirty) {
    for (int i = 0; i < kRows; ++i) {
      lv_obj_set_hidden(wifi_rows[i], i >= shown);
      if (i >= shown) continue;
      text(wifi_names[i], networks[i].name);
      std::snprintf(value, sizeof(value), "%d", networks[i].rssi);
      text(wifi_rssi[i], value);
    }
  }
  if (selection != drawn_selection) {
    for (int i = 0; i < kRows; ++i)
      lv_obj_set_style_bg_opa(wifi_rows[i], i == selection ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
  }
  const bool details_open = details_visible();
  if (wifi_rows_dirty || selection != drawn_selection || details_open != drawn_details) {
    if (details_open) {
      const auto& network = networks[selected];
      std::snprintf(value, sizeof(value), "Channel %u | RSSI %d dBm",
                    network.channel, network.rssi);
      text(wifi_details, value);
    } else {
      text(wifi_details, shown > 0 ? "Swipe to select. Near or tap for details." : "");
    }
  }
  wifi_rows_dirty = false;

  if (selection != drawn_selection || details_open != drawn_details) {
    if (selection >= 0)
      ESP_LOGI(kTag, "Result %d of %u, details %s", selection + 1,
               static_cast<unsigned>(shown), details_open ? "shown" : "hidden");
    drawn_selection = selection;
    drawn_details = details_open;
  }
}

int talker_index(const char* line) {
  if (std::strncmp(line, "GP", 2) == 0) return 0;
  if (std::strncmp(line, "GL", 2) == 0) return 1;
  if (std::strncmp(line, "GA", 2) == 0) return 2;
  if (std::strncmp(line, "GB", 2) == 0 || std::strncmp(line, "BD", 2) == 0) return 3;
  if (std::strncmp(line, "GQ", 2) == 0) return 4;
  if (std::strncmp(line, "GN", 2) == 0) return 5;
  return -1;
}

bool read_field(const char* line, unsigned index, unsigned& value) {
  const char* field = line;
  for (unsigned i = 0; i < index; ++i) {
    field = std::strchr(field, ',');
    if (!field) return false;
    ++field;
  }
  if (!std::isdigit(static_cast<unsigned char>(*field))) return false;
  char* end = nullptr;
  const unsigned long parsed = std::strtoul(field, &end, 10);
  if ((*end != ',' && *end != '\0') || parsed > 99) return false;
  value = static_cast<unsigned>(parsed);
  return true;
}

void parse_gps(char* line, int64_t now_us) {
  if (std::strlen(line) < 10) return;
  const bool gga = std::strncmp(line + 2, "GGA,", 4) == 0;
  const bool gsv = std::strncmp(line + 2, "GSV,", 4) == 0;
  if (!gga && !gsv) return;
  char* checksum = std::strchr(line, '*');
  if (!checksum || std::strlen(checksum + 1) != 2 ||
      !std::isxdigit(static_cast<unsigned char>(checksum[1])) ||
      !std::isxdigit(static_cast<unsigned char>(checksum[2]))) return;
  uint8_t expected = 0;
  for (const char* p = line; p < checksum; ++p) expected ^= *p;
  if (expected != std::strtoul(checksum + 1, nullptr, 16)) return;
  *checksum = '\0';

  if (gsv) {
    // Each fragment repeats the full count. Keep one result per talker.
    const int index = talker_index(line);
    unsigned visible = 0;
    if (index >= 0 && read_field(line, 3, visible)) {
      in_view[index].count = static_cast<int>(visible);
      in_view[index].received_at_us = now_us;
    }
    return;
  }
  unsigned quality = 0;
  unsigned used = 0;
  if (!read_field(line, 6, quality) || !read_field(line, 7, used)) return;
  fix_quality = quality;
  satellites_used = used;
  last_gps_report_us = now_us;
}

void read_gps(int64_t now_us) {
  if (!gps_ready) return;
  uint8_t bytes[512];
  const int count = uart_read_bytes(kGpsUart, bytes, sizeof(bytes), 0);
  if (count <= 0) return;
  gps_bytes_seen = true;
  for (int i = 0; i < count; ++i) {
    const char c = static_cast<char>(bytes[i]);
    if (c == '$') {
      collecting_gps = true;
      gps_length = 0;
    } else if (collecting_gps && c == '\n') {
      gps_line[gps_length] = '\0';
      parse_gps(gps_line, now_us);
      std::memset(gps_line, 0, gps_length);
      collecting_gps = false;
    } else if (collecting_gps && c != '\r') {
      if (gps_length < sizeof(gps_line) - 1) {
        gps_line[gps_length++] = c;
      } else {
        collecting_gps = false;
      }
    }
  }
  std::memset(bytes, 0, count);
}

bool start_gps() {
  uart_config_t config{};
  config.baud_rate = 115200;
  config.data_bits = UART_DATA_8_BITS;
  config.parity = UART_PARITY_DISABLE;
  config.stop_bits = UART_STOP_BITS_1;
  config.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
  config.source_clk = UART_SCLK_DEFAULT;
  return uart_param_config(kGpsUart, &config) == ESP_OK &&
         uart_set_pin(kGpsUart, 17, 18, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) ==
             ESP_OK &&
         uart_driver_install(kGpsUart, 4096, 0, 0, nullptr, 0) == ESP_OK;
}

void draw_gps(int64_t now_us) {
  const bool fresh = last_gps_report_us >= 0 &&
                     now_us - last_gps_report_us < 5000000;
  const bool fix =
      fresh && fix_quality >= 1 && fix_quality <= 5 && satellites_used > 0;
  const char* status = "No UART data";
  if (!gps_ready) status = "GPS serial unavailable";
  else if (fresh) status = fix ? "Satellite fix" : "Searching for satellites";
  else if (last_gps_report_us >= 0) status = "GPS data stale";
  else if (gps_bytes_seen) status = "Decoding GPS data";
  text(gps_status, status);

  char value[48];
  if (fresh) {
    std::snprintf(value, sizeof(value), "Satellites used: %u", satellites_used);
    text(gps_used, value);
  } else {
    text(gps_used, "Satellites used: --");
  }
  for (const auto& system : in_view) {
    if (system.count >= 0 && now_us - system.received_at_us < 15000000) {
      std::snprintf(value, sizeof(value), "%s: %d", system.name, system.count);
    } else {
      std::snprintf(value, sizeof(value), "%s: --", system.name);
    }
    text(system.label, value);
  }
}
}  // namespace

void init(lv_obj_t* parent) {
  wifi_connection = label(parent, 88, 24, 154, kMuted, "Hotspot disconnected");
  lv_obj_set_height(wifi_connection, live_font_16.line_height);
  lv_label_set_long_mode(wifi_connection, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_hidden(wifi_connection, true);
  wifi_page = page(parent, 45, (kRows + 2) * kWifiLineHeight);
  auto* retry = label(wifi_page, 194, 0, 56, kAccent, "Retry");
  lv_obj_set_style_text_decor(retry, LV_TEXT_DECOR_UNDERLINE, 0);
  lv_obj_set_clickable(retry, true);
  lv_obj_add_event_cb(retry, [](lv_event_t*) { board::wifi_next(); }, LV_EVENT_CLICKED, nullptr);
  auto* setup_link = label(wifi_page, 117, 0, 72, kAccent, "Setup");
  lv_obj_set_style_text_decor(setup_link, LV_TEXT_DECOR_UNDERLINE, 0);
  lv_obj_set_clickable(setup_link, true);
  lv_obj_add_event_cb(setup_link, open_wifi_setup, LV_EVENT_CLICKED, nullptr);
  wifi_status = label(wifi_page, 0, 0, 113, kAccent);
  auto* dbm = label(wifi_page, 254, 0, 50, kMuted, "dBm");
  lv_obj_set_style_text_align(dbm, LV_TEXT_ALIGN_RIGHT, 0);
  for (int i = 0; i < kRows; ++i) {
    auto* row = lv_obj_create(wifi_page);
    wifi_rows[i] = row;
    lv_obj_remove_style_all(row);
    lv_obj_set_pos(row, 0, (i + 1) * kWifiLineHeight);
    lv_obj_set_size(row, kWidth, kWifiLineHeight);
    lv_obj_set_scrollable(row, false);
    lv_obj_set_clickable(row, true);
    lv_obj_set_style_bg_color(row, lv_color_hex(kSelected), 0);
    lv_obj_set_style_radius(row, 3, 0);
    lv_obj_add_event_cb(row, tap_result, LV_EVENT_CLICKED, &wifi_rows[i]);
    wifi_names[i] = label(row, 5, 0, 232, kText);
    wifi_rssi[i] = label(row, 250, 0, 54, kAccent);
    lv_obj_set_style_text_align(wifi_rssi[i], LV_TEXT_ALIGN_RIGHT, 0);
  }
  wifi_details = label(wifi_page, 0, (kRows + 1) * kWifiLineHeight, kWidth, kMuted);
  gps_page = page(parent);
  gps_status = label(gps_page, 0, 1, kWidth, kAccent);
  gps_used = label(gps_page, 0, 21, kWidth, kText);
  label(gps_page, 0, 42, kWidth, kMuted, "In view by system");
  for (int i = 0; i < 6; ++i) {
    in_view[i].label =
        label(gps_page, (i % 2) * 150, 62 + (i / 2) * 17, 148, kText);
  }
  gps_ready = start_gps();
}

void set(App app) {
  if (current == app) return;
  if (app != App::Wifi) close_wifi_setup();
  if (current == App::Wifi || app == App::Wifi) {
    hand_near = false;
    tapped_details = false;
    wait_for_far = false;
    drawn_selection = -1;
    drawn_details = false;
    next_connection_refresh_us = 0;
  }
  current = app;
  lv_obj_set_hidden(wifi_page, current != App::Wifi);
  lv_obj_set_hidden(wifi_connection, current != App::Wifi);
  lv_obj_set_hidden(gps_page, current != App::Gps);
}

void request_wifi_scan() { next_scan_us = 0; }

void update(bool voice_busy, int64_t now_us) {
  // The Wi-Fi worker initializes the default event loop after view_init.
  if (!scan_events_ready && current == App::Wifi) {
    scan_events_ready =
        esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_SCAN_DONE,
                                   on_scan_done, nullptr) == ESP_OK;
  }
  read_gps(now_us);
  refresh_wifi_setup();
  if (scanning.load()) {
    poll_scan(now_us);
  } else if (current == App::Wifi && !voice_busy && !board::wifi_setup_pending() && now_us >= next_scan_us) {
    start_scan(now_us);
  }
  if (current == App::Wifi) {
    update_wifi_connection(now_us);
    update_wifi_input();
    draw_wifi(voice_busy);
  }
  if (current == App::Gps) draw_gps(now_us);
}

const char* screen_status() {
  if (current == App::Wifi) return lv_label_get_text(wifi_status);
  if (current == App::Gps) return lv_label_get_text(gps_status);
  return "";
}

WifiViewInfo wifi_view_info() {
  return {shown, shown > 0 ? static_cast<unsigned>(selected + 1) : 0,
          details_visible(), shown_hotspot[0] != '\0'};
}

bool is_scanning() {
  return scanning.load();
}
}  // namespace explorer_apps
