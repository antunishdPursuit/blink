#pragma once

#include <cstdint>
#include "lvgl.h"

namespace diagnostics {
enum class App { None, Mic, Power, Motion, Storage, Touch, I2c };
struct BatteryStatus {
  int percent;
  bool external_power;
  bool charging;
};

// These methods run on the UI task with the LVGL lock held.
void init(lv_obj_t* parent);
void set(App app);
void use_current_action();
void update(int64_t now_us, bool voice_busy);
void request_battery();
BatteryStatus battery_status();
}
