#include "Diagnostics.hpp"

#include "Board.hpp"
#include "LiveFonts.h"
#include "PhotoStorage.hpp"
#include "bmi270.h"
#include "bsp/m5stack_core_s3.h"
#include "driver/i2c_master.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>

namespace diagnostics {
namespace {
constexpr int kPageWidth = 304;
constexpr int kTouchHeight = 110;
constexpr int kRows = 5;
constexpr int kLineBytes = 74;
constexpr uint32_t kInk = 0xE5E9EB;
constexpr uint32_t kMuted = 0xA5B5C2;
constexpr uint32_t kAccent = 0x40E2F4;
constexpr uint32_t kPanel = 0x18303A;
constexpr uint32_t kPaper = 0x0E1821;
constexpr int kI2cTimeoutMs = 8;

struct TaskRequest {
  App app;
  uint32_t revision;
  bool battery_only = false;
};

struct Reading {
  TaskRequest request;
  char rows[kRows][kLineBytes];
};

lv_obj_t* page;
lv_obj_t* title;
lv_obj_t* rows[kRows];
lv_obj_t* action;
lv_obj_t* action_text;
lv_obj_t* meter[2];
lv_obj_t* drawing;
lv_draw_buf_t draw_buffer;
lv_point_t last_point;
bool dragging = false;

App selected = App::None;
uint32_t revision = 0;
int64_t next_read_us = 0;
int64_t next_meter_us = 0;
bool voice_active = false;
bool meter_open = false;
bool read_pending = false;
QueueHandle_t requests;
QueueHandle_t readings;
i2c_master_dev_handle_t power_handle;
std::atomic<uint32_t> battery_cache{0};
i2c_master_dev_handle_t magnetometer;
bmi270_handle_t* motion_handle;
bool motion_streaming = false;

const char* app_title(App app) {
  switch (app) {
    case App::Mic: return "Dual Mic";
    case App::Power: return "Power";
    case App::Motion: return "Motion";
    case App::Storage: return "SD Card";
    case App::Touch: return "Touch";
    case App::I2c: return "Internal I2C";
    case App::None: return "";
  }
  return "";
}

lv_obj_t* label(lv_obj_t* parent, int x, int y, int width, uint32_t color,
                const lv_font_t* font) {
  auto* object = lv_label_create(parent);
  lv_obj_set_pos(object, x, y);
  lv_obj_set_width(object, width);
  lv_obj_set_style_text_font(object, font, 0);
  lv_obj_set_style_text_color(object, lv_color_hex(color), 0);
  lv_label_set_long_mode(object, LV_LABEL_LONG_CLIP);
  lv_label_set_text(object, "");
  return object;
}

void text(lv_obj_t* object, const char* value) {
  if (std::strcmp(lv_label_get_text(object), value))
    lv_label_set_text(object, value);
}

void line(Reading& result, int row, const char* value) {
  std::snprintf(result.rows[row], kLineBytes, "%s", value);
}

esp_err_t open_i2c(uint8_t address, i2c_master_dev_handle_t* handle) {
  const auto bus = bsp_i2c_get_handle();
  if (!bus) return ESP_ERR_INVALID_STATE;
  i2c_device_config_t config{};
  config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  config.device_address = address;
  config.scl_speed_hz = 100000;
  return i2c_master_bus_add_device(bus, &config, handle);
}

bool read_i2c(i2c_master_dev_handle_t handle, uint8_t address, uint8_t* data,
              size_t size = 1) {
  return i2c_master_transmit_receive(handle, &address, 1, data, size,
                                     kI2cTimeoutMs) == ESP_OK;
}

bool write_i2c(i2c_master_dev_handle_t handle, uint8_t address, uint8_t value) {
  const uint8_t data[] = {address, value};
  return i2c_master_transmit(handle, data, sizeof(data), kI2cTimeoutMs) == ESP_OK;
}

void cache_battery(uint8_t source, int state, int capacity) {
  const bool present = (source & 0x08) != 0;
  battery_cache.store((present && capacity >= 0 ? uint32_t(capacity + 1) : 0u) |
                      ((source & 0x20) ? 0x100u : 0u) |
                      (present && state == 1 ? 0x200u : 0u));
}

void read_power(Reading& result, bool battery_only = false) {
  if (!power_handle && open_i2c(0x34, &power_handle) != ESP_OK) {
    battery_cache.store(0);
    line(result, 0, "Power sensor unavailable");
    return;
  }

  uint8_t source = 0;
  uint8_t charge = 0;
  if (!read_i2c(power_handle, 0x00, &source) ||
      !read_i2c(power_handle, 0x01, &charge)) {
    battery_cache.store(0);
    line(result, 0, "Could not read power status");
    return;
  }

  const bool has_battery = source & 0x08;
  const auto battery_state = (charge >> 5) & 0x03;
  uint8_t capacity = 0;
  const bool capacity_valid = has_battery &&
      read_i2c(power_handle, 0xA4, &capacity) && capacity <= 100;
  cache_battery(source, battery_state, capacity_valid ? int(capacity) : -1);
  if (battery_only) return;
  line(result, 0, source & 0x20 ? "External power detected" :
                                has_battery ? "Battery detected" : "No battery detected");
  if (!has_battery) return;
  line(result, 1, battery_state == 1 ? "Charging" :
                  battery_state == 2 ? "Discharging" : "Battery on standby");

  if (capacity_valid)
    std::snprintf(result.rows[2], kLineBytes, "Battery level: %u%%", unsigned(capacity));

  uint8_t voltage[2]{};
  if (read_i2c(power_handle, 0x34, voltage, sizeof(voltage))) {
    const auto millivolts = ((voltage[0] & 0x3F) << 8) | voltage[1];
    if (millivolts >= 2000 && millivolts <= 5000)
      std::snprintf(result.rows[3], kLineBytes, "Battery voltage: %d mV", millivolts);
  }
}

void start_motion() {
  constexpr uint8_t kImuAddress = 0x69;
  if (!motion_handle) {
    bmi270_driver_config_t driver{};
    driver.addr = kImuAddress;
    driver.interface = BMI270_USE_I2C;
    driver.i2c_bus = bsp_i2c_get_handle();
    if (driver.i2c_bus)
      bmi270_create(&driver, &motion_handle);
  }
  if (motion_handle) {
    const bmi270_config_t config{
      BMI270_ACC_ODR_50_HZ, BMI270_ACC_RANGE_4_G,
      BMI270_GYR_ODR_50_HZ, BMI270_GYR_RANGE_250_DPS,
    };
    if (bmi270_start(motion_handle, &config) == ESP_OK)
      motion_streaming = true;
  }
  if (!magnetometer && open_i2c(0x10, &magnetometer) != ESP_OK)
    return;
  // BMM150 power-on from suspend, then normal mode. Raw axes are uncalibrated.
  if (write_i2c(magnetometer, 0x4B, 0x01)) {
    vTaskDelay(pdMS_TO_TICKS(5) + 1);
    uint8_t id = 0;
    if (read_i2c(magnetometer, 0x40, &id) && id == 0x32 &&
        write_i2c(magnetometer, 0x4C, 0x00))
      return;
  }
  i2c_master_bus_rm_device(magnetometer);
  magnetometer = nullptr;
}

void stop_motion() {
  if (motion_streaming) {
    bmi270_stop(motion_handle);
    motion_streaming = false;
  }
  if (magnetometer) {
    write_i2c(magnetometer, 0x4B, 0x00);
    i2c_master_bus_rm_device(magnetometer);
    magnetometer = nullptr;
  }
}

int signed_axis(uint8_t low, uint8_t high, unsigned shift) {
  const unsigned raw = (unsigned(high) << 8 | low) >> shift;
  const unsigned sign = 1u << (15 - shift);
  return raw & sign ? int(raw) - int(sign * 2) : int(raw);
}

void read_motion(Reading& result) {
  float x, y, z;
  line(result, 0, "X         Y         Z");
  if (motion_streaming && bmi270_get_acce_data(motion_handle, &x, &y, &z) == ESP_OK)
    std::snprintf(result.rows[1], kLineBytes, "Accel g:  %+.2f  %+.2f  %+.2f", x, y, z);
  else
    line(result, 1, "Accelerometer unavailable");

  if (motion_streaming && bmi270_get_gyro_data(motion_handle, &x, &y, &z) == ESP_OK)
    std::snprintf(result.rows[2], kLineBytes, "Gyro deg/s:  %+.1f  %+.1f  %+.1f", x, y, z);
  else
    line(result, 2, "Gyroscope unavailable");

  uint8_t data[7]{};
  if (magnetometer && read_i2c(magnetometer, 0x42, data, sizeof(data)) &&
      (data[6] & 1)) {
    std::snprintf(result.rows[3], kLineBytes, "Mag raw:  %+d  %+d  %+d",
                  signed_axis(data[0], data[1], 3),
                  signed_axis(data[2], data[3], 3),
                  signed_axis(data[4], data[5], 1));
  } else {
    line(result, 3, magnetometer ? "Waiting for magnetometer" :
                                  "Magnetometer unavailable");
  }
}

esp_err_t list_card(const char* root, void* context) {
  auto& result = *static_cast<Reading*>(context);
  if (auto* directory = opendir(root)) {
    line(result, 0, "Card contents (read-only)");
    int row = 1;
    errno = 0;
    while (row < kRows) {
      const auto* entry = readdir(directory);
      if (!entry) break;
      if (!std::strcmp(entry->d_name, ".") || !std::strcmp(entry->d_name, ".."))
        continue;
      auto& output = result.rows[row++];
      for (size_t i = 0; i < sizeof(output) - 1 && entry->d_name[i]; ++i) {
        unsigned char ch = entry->d_name[i];
        output[i] = ch >= 32 && ch < 127 ? static_cast<char>(ch) : '?';
      }
    }
    if (row == 1)
      line(result, 1, errno ? "Could not read folder" : "No files found");
    closedir(directory);
  } else {
    line(result, 0, "Could not read card folder");
  }
  return ESP_OK;
}

void read_storage(Reading& result) {
  const auto error = photo_storage::with_card(list_card, &result);
  if (error == ESP_ERR_TIMEOUT)
    line(result, 0, "Display busy. Tap Refresh.");
  else if (error == ESP_ERR_INVALID_STATE)
    line(result, 0, "Card could not be unmounted");
  else if (error != ESP_OK)
    line(result, 0, "No readable microSD card");
}

void probe_bus(Reading& result) {
  const auto bus = bsp_i2c_get_handle();
  if (!bus) {
    line(result, 0, "Internal bus unavailable");
    return;
  }
  unsigned count = 0;
  constexpr int kAddressesPerRow = 7;
  constexpr int kAddressChars = 5;
  for (unsigned address = 0x08; address <= 0x77; ++address) {
    const auto error = i2c_master_probe(bus, address, kI2cTimeoutMs);
    if (error == ESP_ERR_TIMEOUT) {
      line(result, 0, "Internal bus timed out");
      return;
    }
    if (error != ESP_OK) continue;
    const auto row = 1 + count / kAddressesPerRow;
    if (row < kRows) {
      char* spot = result.rows[row] + (count % kAddressesPerRow) * kAddressChars;
      std::snprintf(spot, kAddressChars + 1, "0x%02X ", address);
    }
    ++count;
  }
  std::snprintf(result.rows[0], kLineBytes, "%u addresses responding", count);
}

void worker(void*) {
  TaskRequest request{};
  bool on_motion_page = false;
  for (;;) {
    if (xQueueReceive(requests, &request, portMAX_DELAY) != pdTRUE) continue;
    if (request.battery_only) {
      Reading snapshot{request, {}};
      read_power(snapshot, true);
      continue;
    }
    if (request.app == App::Motion && !on_motion_page) start_motion();
    if (request.app != App::Motion && on_motion_page) stop_motion();
    on_motion_page = request.app == App::Motion;

    Reading result{request, {}};
    switch (request.app) {
      case App::Power: read_power(result); break;
      case App::Motion: read_motion(result); break;
      case App::Storage: read_storage(result); break;
      case App::I2c: probe_bus(result); break;
      default: continue;
    }
    xQueueOverwrite(readings, &result);
  }
}

void request_read(App app) {
  if (!requests || !readings) {
    text(rows[0], "Diagnostics unavailable");
    return;
  }
  const TaskRequest request{app, revision};
  xQueueOverwrite(requests, &request);
  read_pending = true;
}

void stop_meter() {
  if (meter_open) board::audio_meter_stop();
  meter_open = false;
  for (auto* bar : meter) lv_bar_set_value(bar, 0, LV_ANIM_OFF);
}

void clear_drawing() {
  dragging = false;
  if (drawing) lv_canvas_fill_bg(drawing, lv_color_hex(kPaper), LV_OPA_COVER);
}

void draw_line(lv_point_t from, lv_point_t to) {
  const int dx = std::abs(to.x - from.x);
  const int dy = -std::abs(to.y - from.y);
  const int step_x = from.x < to.x ? 1 : -1;
  const int step_y = from.y < to.y ? 1 : -1;
  const uint16_t color = lv_color_to_u16(lv_color_hex(kAccent));
  int error = dx + dy;
  for (;;) {
    for (int offset_y = -1; offset_y <= 1; ++offset_y) {
      const int y = from.y + offset_y;
      if (y < 0 || y >= kTouchHeight) continue;
      auto* row = reinterpret_cast<uint16_t*>(draw_buffer.data + y * draw_buffer.header.stride);
      for (int offset_x = -1; offset_x <= 1; ++offset_x) {
        const int x = from.x + offset_x;
        if (x >= 0 && x < kPageWidth) row[x] = color;
      }
    }
    if (from.x == to.x && from.y == to.y) break;
    const int twice_error = error * 2;
    if (twice_error >= dy) { error += dy; from.x += step_x; }
    if (twice_error <= dx) { error += dx; from.y += step_y; }
  }
  lv_obj_invalidate(drawing);
}

void handle_touch(lv_event_t* event) {
  const auto code = lv_event_get_code(event);
  if (code == LV_EVENT_PRESS_LOST || code == LV_EVENT_RELEASED) {
    dragging = false;
    return;
  }
  if (code != LV_EVENT_PRESSING && code != LV_EVENT_PRESSED) return;
  const auto input = lv_indev_active();
  if (!input) return;
  lv_area_t canvas_area{};
  lv_obj_get_coords(drawing, &canvas_area);
  lv_point_t point{};
  lv_indev_get_point(input, &point);
  point.x -= canvas_area.x1;
  point.y -= canvas_area.y1;
  if (point.x < 0 || point.x >= kPageWidth || point.y < 0 || point.y >= kTouchHeight) {
    dragging = false;
    return;
  }
  draw_line(dragging ? last_point : point, point);
  last_point = point;
  dragging = true;
}

void activate(lv_event_t*) {
  switch (selected) {
    case App::Touch:
      clear_drawing();
      break;
    case App::Mic:
      if (voice_active) return;
      if (meter_open) {
        stop_meter();
        text(action_text, "Test");
      } else if (board::audio_meter_start() == ESP_OK) {
        meter_open = true;
        next_meter_us = 0;
        text(action_text, "End");
      } else {
        text(rows[2], "Microphone unavailable");
      }
      break;
    case App::Storage:
    case App::I2c:
      if (read_pending) return;
      text(rows[0], selected == App::I2c ? "Scanning..." : "Reading card...");
      for (int i = 1; i < kRows; ++i) text(rows[i], "");
      request_read(selected);
      break;
    default:
      break;
  }
}

}  // namespace

void init(lv_obj_t* parent) {
  page = lv_obj_create(parent);
  lv_obj_remove_style_all(page);
  lv_obj_set_pos(page, 8, 43);
  lv_obj_set_size(page, kPageWidth, 151);
  lv_obj_set_scrollable(page, false);
  lv_obj_set_clickable(page, false);

  title = label(page, 0, 0, 196, kAccent, &live_font_18);
  for (int i = 0; i < kRows; ++i)
    rows[i] = label(page, 0, 35 + i * 20, kPageWidth, i ? kMuted : kInk, &live_font_16);

  action = lv_button_create(page);
  lv_obj_set_pos(action, 224, 0);
  lv_obj_set_size(action, 80, 32);
  lv_obj_set_style_radius(action, 8, 0);
  lv_obj_set_style_bg_color(action, lv_color_hex(kPanel), 0);
  lv_obj_set_style_shadow_width(action, 0, 0);
  action_text = label(action, 0, 0, 76, kInk, &live_font_16);
  lv_obj_set_style_text_align(action_text, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_center(action_text);
  lv_obj_add_event_cb(action, activate, LV_EVENT_CLICKED, nullptr);

  for (int i = 0; i < 2; ++i) {
    meter[i] = lv_bar_create(page);
    lv_obj_set_pos(meter[i], 55, 38 + i * 20);
    lv_obj_set_size(meter[i], 240, 12);
    lv_obj_set_style_bg_color(meter[i], lv_color_hex(kPanel), LV_PART_MAIN);
    lv_obj_set_style_bg_color(meter[i], lv_color_hex(kAccent), LV_PART_INDICATOR);
    lv_bar_set_range(meter[i], 0, 32768);
    lv_obj_set_hidden(meter[i], true);
  }

  constexpr auto format = LV_COLOR_FORMAT_RGB565;
  constexpr size_t bytes = LV_DRAW_BUF_SIZE(kPageWidth, kTouchHeight, format);
  auto* pixels = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (pixels && lv_draw_buf_init(&draw_buffer, kPageWidth, kTouchHeight, format,
                                  LV_STRIDE_AUTO, pixels, bytes) == LV_RESULT_OK) {
    drawing = lv_canvas_create(page);
    lv_canvas_set_draw_buf(drawing, &draw_buffer);
    lv_obj_set_pos(drawing, 0, 37);
    lv_obj_set_scrollable(drawing, false);
    lv_obj_set_clickable(drawing, true);
    lv_obj_add_event_cb(drawing, handle_touch, LV_EVENT_ALL, nullptr);
    lv_obj_set_hidden(drawing, true);
  } else {
    heap_caps_free(pixels);
  }

  requests = xQueueCreate(1, sizeof(TaskRequest));
  readings = xQueueCreate(1, sizeof(Reading));
  if (!requests || !readings ||
      xTaskCreate(worker, "device_diag", 4096, nullptr, 2, nullptr) != pdPASS) {
    if (requests) vQueueDelete(requests);
    if (readings) vQueueDelete(readings);
    requests = readings = nullptr;
  }
  lv_obj_set_hidden(page, true);
}

void set(App app) {
  if (!page || selected == app) return;
  if (selected == App::Mic) stop_meter();
  selected = app;
  ++revision;
  read_pending = false;
  next_read_us = 0;

  if (requests) {
    const TaskRequest clear{App::None, revision};
    xQueueOverwrite(requests, &clear);
  }
  lv_obj_set_hidden(page, app == App::None);
  if (app == App::None) return;
  text(title, app_title(app));
  for (auto* row : rows) text(row, "");
  for (auto* bar : meter) lv_obj_set_hidden(bar, app != App::Mic);
  if (drawing) lv_obj_set_hidden(drawing, app != App::Touch);
  lv_obj_set_hidden(action, app == App::Power || app == App::Motion);

  switch (app) {
    case App::Mic:
      text(action_text, "Test");
      text(rows[0], "Left");
      text(rows[1], "Right");
      text(rows[2], "Tap Test for local mic levels");
      break;
    case App::Touch:
      text(action_text, "Clear");
      if (drawing) clear_drawing();
      else text(rows[0], "Touch canvas unavailable");
      break;
    case App::Storage:
      text(action_text, "Refresh");
      text(rows[0], "Reading card...");
      request_read(app);
      break;
    case App::I2c:
      text(action_text, "Scan");
      text(rows[0], "Scanning...");
      request_read(app);
      break;
    case App::Power:
    case App::Motion:
      text(rows[0], "Reading...");
      request_read(app);
      break;
    case App::None:
      break;
  }
}

void request_battery() {
  if (!requests || selected != App::None) return;
  const TaskRequest request{App::None, revision, true};
  // Let pending diagnostics take priority instead of replacing their request.
  xQueueSend(requests, &request, 0);
}

BatteryStatus battery_status() {
  const auto value = battery_cache.load();
  return {int(value & 0xFFu) - 1, bool(value & 0x100u), bool(value & 0x200u)};
}

void use_current_action() {
  if (selected == App::Storage || selected == App::I2c || selected == App::Touch)
    activate(nullptr);
}

void update(int64_t now_us, bool voice_busy) {
  if (!page) return;
  const bool voice_was_active = voice_active;
  voice_active = voice_busy;
  Reading result{};
  if (readings && xQueueReceive(readings, &result, 0) == pdTRUE &&
      result.request.revision == revision) {
    read_pending = false;
    for (int i = 0; i < kRows; ++i) text(rows[i], result.rows[i]);
    next_read_us = now_us + (selected == App::Power ? 600000 : 200000);
  }

  if ((selected == App::Power || selected == App::Motion) &&
      !read_pending && now_us >= next_read_us) {
    request_read(selected);
    next_read_us = now_us + 600000;
  }

  if (selected != App::Mic) return;
  if (voice_busy) {
    if (!voice_was_active) {
      stop_meter();
      text(action_text, "Live");
      text(rows[2], "Waiting for voice audio");
    }
    lv_obj_add_state(action, LV_STATE_DISABLED);
  } else {
    lv_obj_remove_state(action, LV_STATE_DISABLED);
    if (voice_was_active) {
      stop_meter();
      text(action_text, "Test");
      text(rows[2], "Tap Test for local mic levels");
    }
  }
  if ((!voice_busy && !meter_open) || now_us < next_meter_us) return;
  next_meter_us = now_us + 80000;

  uint16_t left = 0, right = 0;
  const auto error = board::audio_read_levels(left, right);
  if (error == ESP_OK) {
    lv_bar_set_value(meter[0], left, LV_ANIM_OFF);
    lv_bar_set_value(meter[1], right, LV_ANIM_OFF);
    text(rows[2], voice_busy ? "Mic levels while Blink is live" :
                               "Local sound levels");
  } else if (voice_busy) {
    text(rows[2], "Waiting for voice audio");
  } else if (error != ESP_ERR_TIMEOUT) {
    stop_meter();
    text(action_text, "Test");
    text(rows[2], "Microphone unavailable");
  }
}
}
