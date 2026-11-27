#pragma once

#include <cstdint>
#include "lvgl.h"

namespace explorer_apps {
enum class App { Voice, Wifi, Gps };
struct WifiViewInfo {
  unsigned count;
  unsigned selected;
  bool details;
  bool hotspot_connected;
};

// Call the view methods on the UI thread with the LVGL lock held.
void init(lv_obj_t* parent);
void set(App app);
void request_wifi_scan();
void update(bool voice_busy, int64_t now_us);
// Fixed status and counts only. The returned label is valid until the next UI update.
const char* screen_status();
WifiViewInfo wifi_view_info();

// Safe to read from the voice/session task.
bool is_scanning();
}
