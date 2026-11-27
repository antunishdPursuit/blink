#include "TouchlessInput.hpp"

#include "Paj7620Init.hpp"
#include "bsp/m5stack_core_s3.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <algorithm>
#include <cstdint>

namespace touchless_input {
namespace {
constexpr char kTag[] = "Touchless";
constexpr int kI2cTimeoutMs = 10;
constexpr int64_t kRetryUs = 5000000;
constexpr int64_t kProximityPollUs = 50000;
constexpr int64_t kSwipeCooldownUs = 400000;
constexpr int64_t kWaveHoldUs = 1000000;
constexpr uint8_t kGestureAddress = 0x73;
constexpr uint8_t kProximityAddress = 0x23;
constexpr gpio_num_t kPortASda = GPIO_NUM_2;
constexpr gpio_num_t kPortAScl = GPIO_NUM_1;
constexpr uint32_t kBusEnable = IO_EXPANDER_PIN_NUM_1;
constexpr uint32_t kBoostEnable = IO_EXPANDER_PIN_NUM_15;
constexpr uint32_t kUsbOtg = BSP_USB_EN;
constexpr uint32_t kPowerPins = kBusEnable | kBoostEnable | kUsbOtg;

TaskHandle_t worker = nullptr;
portMUX_TYPE mailbox_lock = portMUX_INITIALIZER_UNLOCKED;
bool active = false;
bool diagnostics_active = false;
uint32_t generation = 0;
Input latest;
const char* port_power_status = "initialization not run";

esp_err_t attach_sensor(i2c_master_bus_handle_t bus, uint8_t address,
                        i2c_master_dev_handle_t& sensor) {
  if (sensor) return ESP_OK;
  i2c_device_config_t config{};
  config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  config.device_address = address;
  config.scl_speed_hz = 100000;
  return i2c_master_bus_add_device(bus, &config, &sensor);
}

bool open_sensor(i2c_master_bus_handle_t bus, uint8_t address,
                 i2c_master_dev_handle_t& sensor) {
  return bus && i2c_master_probe(bus, address, kI2cTimeoutMs) == ESP_OK &&
         attach_sensor(bus, address, sensor) == ESP_OK;
}

bool write_register(i2c_master_dev_handle_t sensor, uint8_t reg, uint8_t value) {
  const uint8_t data[] = {reg, value};
  return i2c_master_transmit(sensor, data, sizeof(data), kI2cTimeoutMs) == ESP_OK;
}

bool read_register(i2c_master_dev_handle_t sensor, uint8_t reg, uint8_t* data,
                   size_t size) {
  return i2c_master_transmit_receive(sensor, &reg, 1, data, size,
                                     kI2cTimeoutMs) == ESP_OK;
}

esp_err_t read_gesture_register(i2c_master_dev_handle_t sensor, uint8_t reg,
                                uint8_t* data, size_t size) {
  // PixArt's single and burst reads end the register write with a STOP.
  // The dedicated Port A controller is used only by this task.
  const auto write = i2c_master_transmit(sensor, &reg, 1, kI2cTimeoutMs);
  if (write != ESP_OK) return write;
  esp_rom_delay_us(5);  // Standard-mode bus-free time before the next START.
  return i2c_master_receive(sensor, data, size, kI2cTimeoutMs);
}

bool rail_levels(esp_io_expander_handle_t io, uint32_t& levels) {
  uint32_t cached_levels = 0;
  uint32_t direction = 0;
  return io && io->read_direction_reg(io, &direction) == ESP_OK &&
         (direction & kPowerPins) == 0 &&   // AW9523 uses zero for output.
         io->read_output_reg(io, &cached_levels) == ESP_OK &&
         esp_io_expander_get_level(io, kPowerPins, &levels) == ESP_OK &&
         levels == (cached_levels & kPowerPins);
}

bool rail_is(esp_io_expander_handle_t io, uint32_t expected) {
  uint32_t levels = 0;
  return rail_levels(io, levels) && levels == expected;
}

const char* bus_source_blocker() {
  static i2c_master_dev_handle_t pmic = nullptr;
  uint8_t power = 0;
  uint8_t adc = 0;
  uint8_t ts_mode = 0;
  uint8_t ts[2]{};
  if (!open_sensor(bsp_i2c_get_handle(), 0x34, pmic) ||
      !read_register(pmic, 0x00, &power, 1) ||
      !read_register(pmic, 0x30, &adc, 1) ||
      !read_register(pmic, 0x50, &ts_mode, 1) ||
      !read_register(pmic, 0x36, ts, sizeof(ts))) {
    return "skipped; PMU state unavailable";
  }
  if (!(power & 0x08)) return "skipped; battery not detected";
  if (!(adc & 0x02)) return "skipped; TS ADC channel disabled";
  if (!(ts_mode & 0x10)) return "skipped; TS configured for charger temperature";

  const unsigned raw_ts = ((ts[0] & 0x3Fu) << 8) | ts[1];
  // An external BUS_OUT supply and a saturated ADC reading both exceed this limit.
  return raw_ts > 4000 ? "skipped; BUS_OUT is powered or TS is out of range" : nullptr;
}

bool start_accessory_rail(esp_io_expander_handle_t io) {
  if (esp_io_expander_set_level(io, kBoostEnable, 1) != ESP_OK ||
      !rail_is(io, kBoostEnable)) return false;

  // Match M5Unified's incremental BUS_OUT_EN precharge. The BSP expander
  // writes at 400 kHz, so hold each pulse ~200 us longer than the 100 kHz sequence.
  for (uint32_t pulse = 0; pulse < 8; ++pulse) {
    if (esp_io_expander_set_level(io, kBusEnable, 1) != ESP_OK) return false;
    esp_rom_delay_us(200 + pulse * 16);
    if (esp_io_expander_set_level(io, kBusEnable, 0) != ESP_OK ||
        !rail_is(io, kBoostEnable)) return false;
    esp_rom_delay_us(1000);
  }
  return esp_io_expander_set_level(io, kBusEnable, 1) == ESP_OK &&
         rail_is(io, kBoostEnable | kBusEnable);
}

bool stop_accessory_rail(esp_io_expander_handle_t io) {
  uint32_t cached_levels = 0;
  uint32_t levels = 0;
  if (io->read_output_reg(io, &cached_levels) != ESP_OK ||
      esp_io_expander_get_level(io, kPowerPins, &levels) != ESP_OK ||
      ((cached_levels | levels) & kUsbOtg) != 0) return false;

  // Force the whole cached output through the BSP driver after a failed I2C
  // write. Its set-level helper can skip a write if the cache already matches.
  // Stop the boost before releasing BUS_OUT direction to let the rail discharge.
  const uint32_t bus_level = levels & kBusEnable;
  const uint32_t output = (cached_levels & ~(kBoostEnable | kBusEnable)) | bus_level;
  if (io->write_output_reg(io, output) != ESP_OK || !rail_is(io, bus_level))
    return false;
  if (bus_level != 0) vTaskDelay(pdMS_TO_TICKS(200) + 1);
  return esp_io_expander_set_level(io, kBusEnable, 0) == ESP_OK && rail_is(io, 0);
}

esp_err_t open_port_a(i2c_master_bus_handle_t& bus) {
  if (!bus) {
    // Port A uses its own controller. The BSP owns the internal I2C bus.
    static_assert(BSP_I2C_NUM == I2C_NUM_1);
    i2c_master_bus_config_t config{};
    config.i2c_port = I2C_NUM_0;
    config.sda_io_num = kPortASda;
    config.scl_io_num = kPortAScl;
    config.clk_source = I2C_CLK_SRC_DEFAULT;
    config.glitch_ignore_cnt = 7;
    config.flags.enable_internal_pullup = true;
    return i2c_new_master_bus(&config, &bus);
  }
  return ESP_OK;
}

enum class GestureStage { Untried, Bus, Probe, Attach, Bank, ReadId, Id, Write, Ready };

struct GestureSetup {
  GestureStage stage = GestureStage::Untried;
  esp_err_t error = ESP_OK;
  unsigned detail = 0;
};

GestureSetup start_gesture(i2c_master_bus_handle_t& bus,
                           i2c_master_dev_handle_t& sensor) {
  constexpr uint8_t bank = 0xEF;
  auto result = open_port_a(bus);
  if (result != ESP_OK) return {GestureStage::Bus, result};

  // An address-only write is the wake command. A waking PAJ7620 can NACK it.
  result = i2c_master_probe(bus, kGestureAddress, kI2cTimeoutMs);
  if (result == ESP_ERR_NOT_FOUND) {
    vTaskDelay(pdMS_TO_TICKS(2));
    result = i2c_master_probe(bus, kGestureAddress, kI2cTimeoutMs);
  }
  if (result != ESP_OK) {
    const unsigned levels = (gpio_get_level(kPortASda) << 1) | gpio_get_level(kPortAScl);
    return {GestureStage::Probe, result, levels};
  }
  vTaskDelay(pdMS_TO_TICKS(2));  // Sensor needs >400 us after wake.

  result = attach_sensor(bus, kGestureAddress, sensor);
  if (result != ESP_OK) return {GestureStage::Attach, result};
  const uint8_t bank_zero[] = {bank, 0};
  result = i2c_master_transmit(sensor, bank_zero, sizeof(bank_zero), kI2cTimeoutMs);
  if (result != ESP_OK) return {GestureStage::Bank, result};
  uint8_t id[2]{};
  result = read_gesture_register(sensor, 0x00, id, sizeof(id));
  if (result != ESP_OK) return {GestureStage::ReadId, result};
  const unsigned part_id = (static_cast<unsigned>(id[1]) << 8) | id[0];
  if (part_id != 0x7620) return {GestureStage::Id, ESP_ERR_INVALID_RESPONSE, part_id};

  for (const auto& reg : Paj7620Init) {
    result = i2c_master_transmit(sensor, reg, sizeof(reg), kI2cTimeoutMs);
    if (result != ESP_OK) return {GestureStage::Write, result, reg[0]};
  }
  result = i2c_master_transmit(sensor, bank_zero, sizeof(bank_zero), kI2cTimeoutMs);
  return result == ESP_OK ? GestureSetup{GestureStage::Ready} :
                            GestureSetup{GestureStage::Write, result, bank};
}

void log_gesture_setup(const GestureSetup& setup) {
  const char* error = esp_err_to_name(setup.error);
  switch (setup.stage) {
    case GestureStage::Bus:
      ESP_LOGW(kTag, "Port A gesture unavailable at controller initialization: %s", error);
      break;
    case GestureStage::Probe:
      ESP_LOGW(kTag, "Port A gesture unavailable at address probe: %s, SDA=%u SCL=%u",
               error, (setup.detail >> 1) & 1u, setup.detail & 1u);
      break;
    case GestureStage::Attach:
      ESP_LOGW(kTag, "Port A gesture acknowledged, device registration failed: %s", error);
      break;
    case GestureStage::Bank:
      ESP_LOGW(kTag, "Port A gesture acknowledged, bank select failed: %s", error);
      break;
    case GestureStage::ReadId:
      ESP_LOGW(kTag, "Port A gesture acknowledged, part-ID read failed: %s", error);
      break;
    case GestureStage::Id:
      ESP_LOGW(kTag, "Port A gesture unexpected part ID: 0x%04X", setup.detail);
      break;
    case GestureStage::Write:
      ESP_LOGW(kTag, "Port A gesture configuration failed at register 0x%02X: %s",
               setup.detail, error);
      break;
    case GestureStage::Ready:
      ESP_LOGI(kTag, "Port A gesture ready");
      break;
    case GestureStage::Untried: break;
  }
}

Gesture decode_gesture(uint8_t direction_flags, uint8_t other_flags) {
  // Keep the high-rate U127 orientation used in the existing DFRobot proof.
  // The reference driver gives the Wave flag priority over direction flags.
  if (other_flags & 0x01) return Gesture::Wave;
  switch (direction_flags) {
    case 0x00: return Gesture::None;
    case 0x01: return Gesture::Right;
    case 0x02: return Gesture::Left;
    case 0x04: return Gesture::Up;
    case 0x08: return Gesture::Down;
    case 0x10: return Gesture::Forward;
    case 0x20: return Gesture::Backward;
    case 0x40: return Gesture::Clockwise;
    case 0x80: return Gesture::Counterclockwise;
    default: return Gesture::Mixed;
  }
}

bool start_proximity(i2c_master_dev_handle_t& sensor) {
  constexpr uint8_t control = 0x81;
  constexpr uint8_t led = 0x82;
  constexpr uint8_t pulses = 0x83;
  constexpr uint8_t rate = 0x84;
  // Match the isolated LTR553 proof's 40 kHz, 100% duty, 100 mA LED pulse.
  constexpr uint8_t led_config = (1 << 5) | (3 << 3) | 4;
  return open_sensor(bsp_i2c_get_handle(), kProximityAddress, sensor) &&
         write_register(sensor, control, 0x00) &&
         write_register(sensor, led, led_config) &&
         write_register(sensor, pulses, 1) &&
         write_register(sensor, rate, 0x00) &&  // 50 ms per measurement.
         write_register(sensor, control, 0x02);
}

struct ProximityFilter {
  // Use the observed raw values, with room below the ~148 hand-near peak.
  // Use two readings per transition and a lower threshold to clear near.
  int baseline = 2047;
  unsigned consecutive = 0;
  bool near = false;

  void sample(int raw) {
    baseline = std::min(baseline, raw);
    const bool candidate = near ? raw > baseline + 15 : raw >= baseline + 30;
    if (candidate == near) consecutive = 0;
    else if (++consecutive == 2) {
      near = candidate;
      consecutive = 0;
    }
  }
};

void poll_sensors(void*) {
  i2c_master_bus_handle_t gesture_bus = nullptr;
  i2c_master_dev_handle_t gesture = nullptr;
  i2c_master_dev_handle_t proximity = nullptr;
  bool gesture_ready = false;
  bool gesture_attempted = false;
  bool discard_stale_flags = false;
  unsigned gesture_read_errors = 0;
  bool proximity_ready = false;
  bool power_reported = false;
  GestureSetup last_setup;
  bool proximity_reported = false;
  int64_t gesture_retry_us = 0;
  int64_t proximity_retry_us = 0;
  int64_t next_proximity_us = 0;
  int64_t next_swipe_us = 0;
  int64_t wave_hold_until_us = 0;
  uint32_t previous_generation = 0;
  ProximityFilter proximity_filter;

  for (;;) {
    portENTER_CRITICAL(&mailbox_lock);
    const bool visible = active;
    const bool diagnose_gestures = diagnostics_active;
    const uint32_t current_generation = generation;
    portEXIT_CRITICAL(&mailbox_lock);
    if (!visible) {
      ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
      continue;
    }

    const int64_t now = esp_timer_get_time();
    const bool reopened = current_generation != previous_generation;
    previous_generation = current_generation;
    if (reopened) {
      proximity_filter = {};
      next_swipe_us = now + kSwipeCooldownUs;
      wave_hold_until_us = 0;
      last_setup = {};
      discard_stale_flags = true;
    }

    if (!diagnose_gestures && !proximity_ready && now >= proximity_retry_us) {
      proximity_ready = start_proximity(proximity);
      if (proximity_ready || !proximity_reported)
        ESP_LOGI(kTag, "Built-in proximity %s", proximity_ready ? "ready" : "unavailable");
      proximity_reported = true;
      proximity_retry_us = now + kRetryUs;
      next_proximity_us = now + kProximityPollUs;
    }
    if (!diagnose_gestures && proximity_ready && now >= next_proximity_us) {
      next_proximity_us = now + kProximityPollUs;
      uint8_t raw[2]{};
      if (read_register(proximity, 0x8D, raw, sizeof(raw))) {
        proximity_filter.sample(((raw[1] & 7) << 8) | raw[0]);
      } else {
        ESP_LOGI(kTag, "Built-in proximity lost; retrying");
        proximity_ready = false;
        proximity_filter = {};
        proximity_retry_us = now + kRetryUs;
      }
    }

    if (!gesture_ready && now >= gesture_retry_us) {
      if (!power_reported) ESP_LOGI(kTag, "Port A power %s", port_power_status);
      const auto setup = start_gesture(gesture_bus, gesture);
      gesture_ready = setup.stage == GestureStage::Ready;
      gesture_attempted = true;
      discard_stale_flags = true;
      gesture_read_errors = 0;
      if (setup.stage != last_setup.stage || setup.error != last_setup.error ||
          setup.detail != last_setup.detail) log_gesture_setup(setup);
      last_setup = setup;
      power_reported = true;
      gesture_retry_us = now + kRetryUs;
      next_swipe_us = now + kSwipeCooldownUs;
    }
    int swipe = 0;
    Gesture detected = Gesture::None;
    if (gesture_ready) {
      // Drain the flags even while a prior gesture is settling. A wave or
      // combined gesture is ignored rather than interpreted as a swipe.
      uint8_t wave_flags = 0;
      uint8_t direction_flags = 0;
      auto error = read_gesture_register(gesture, 0x44, &wave_flags, 1);
      if (error == ESP_OK &&
          (discard_stale_flags || !diagnose_gestures || !(wave_flags & 0x01)))
        error = read_gesture_register(gesture, 0x43, &direction_flags, 1);
      if (error != ESP_OK) {
        if (++gesture_read_errors >= 3) {
          ESP_LOGI(kTag, "Port A gesture flag reads failed; retrying: %s",
                   esp_err_to_name(error));
          gesture_ready = false;
          gesture_retry_us = now + kRetryUs;
        }
      } else {
        gesture_read_errors = 0;
        if (diagnose_gestures) {
          // Drain any flags left from before opening the view or recovering.
          if (!discard_stale_flags && now >= wave_hold_until_us) {
            detected = decode_gesture(direction_flags, wave_flags);
            if (detected == Gesture::Wave) wave_hold_until_us = now + kWaveHoldUs;
          }
        } else if (now >= next_swipe_us && wave_flags == 0) {
          if (direction_flags == 0x01) swipe = 1;
          if (direction_flags == 0x02) swipe = -1;
          if (swipe) next_swipe_us = now + kSwipeCooldownUs;
        }
        discard_stale_flags = false;
      }
    }

    bool published_swipe = false;
    portENTER_CRITICAL(&mailbox_lock);
    if (generation == current_generation) {
      latest.near = proximity_filter.near;
      latest.gesture_status = gesture_ready ? GestureStatus::Ready :
                              gesture_attempted ? GestureStatus::Unavailable :
                                                  GestureStatus::Starting;
      if (detected != Gesture::None) {
        latest.gesture = detected;
        ++latest.gesture_count;
      }
      if (swipe) {
        latest.swipe = swipe;
        published_swipe = true;
      }
    }
    portEXIT_CRITICAL(&mailbox_lock);
    if (published_swipe) ESP_LOGI(kTag, "Port A swipe %s", swipe < 0 ? "left" : "right");
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(25));
  }
}
}  // namespace

void init_port_a_power() {
  const auto io = bsp_io_expander_init();
  uint32_t levels = 0;
  if (!rail_levels(io, levels)) {
    port_power_status = "skipped; cannot verify expander outputs";
  } else if (levels == (kBoostEnable | kBusEnable)) {
    port_power_status = "already enabled";
  } else if (levels != 0) {
    port_power_status = "skipped; power-direction outputs already active";
  } else if (const char* blocker = bus_source_blocker()) {
    port_power_status = blocker;
  } else if (start_accessory_rail(io)) {
    port_power_status = "enabled";
  } else {
    port_power_status = stop_accessory_rail(io) ? "startup failed; outputs restored" :
                                                "startup failed; outputs unconfirmed";
  }
  ESP_LOGI(kTag, "Port A power %s", port_power_status);
}

void set_active(bool enabled, bool diagnostics) {
  portENTER_CRITICAL(&mailbox_lock);
  active = enabled;
  diagnostics_active = enabled && diagnostics;
  latest = {};
  ++generation;
  portEXIT_CRITICAL(&mailbox_lock);
  if (enabled && !worker) {
    if (xTaskCreate(poll_sensors, "touchless", 3072, nullptr, 2, &worker) != pdPASS) {
      ESP_LOGW(kTag, "Hand input task unavailable");
      portENTER_CRITICAL(&mailbox_lock);
      latest.gesture_status = GestureStatus::Unavailable;
      portEXIT_CRITICAL(&mailbox_lock);
      return;
    }
  }
  if (worker) xTaskNotifyGive(worker);
}

Input read() {
  portENTER_CRITICAL(&mailbox_lock);
  const Input result = latest;
  latest.swipe = 0;
  latest.gesture = Gesture::None;
  portEXIT_CRITICAL(&mailbox_lock);
  return result;
}

const char* gesture_name(Gesture gesture) {
  switch (gesture) {
    case Gesture::Left: return "Left";
    case Gesture::Right: return "Right";
    case Gesture::Up: return "Up";
    case Gesture::Down: return "Down";
    case Gesture::Forward: return "Forward";
    case Gesture::Backward: return "Backward";
    case Gesture::Clockwise: return "Clockwise";
    case Gesture::Counterclockwise: return "Counterclockwise";
    case Gesture::Wave: return "Wave";
    case Gesture::Mixed: return "Mixed";
    case Gesture::None: return "None";
  }
  return "None";
}
}
