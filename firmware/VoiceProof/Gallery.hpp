#pragma once

#include "lvgl.h"

namespace gallery {
struct ScreenInfo {
  const char* title;
  const char* status;
  bool can_enlarge;
};

struct Image {
  // Sample pixels are immutable flash data. A null pointer selects the most
  // recent camera photo, which is read separately under its photo mutex.
  const uint8_t* sample_pixels = nullptr;
  unsigned width = 0;
  unsigned height = 0;
};

// Call on the UI task with its LVGL lock held.
void init(lv_obj_t* parent, void (*open_full_size)());
void show(bool visible);
void update();
bool show_latest_capture();
ScreenInfo screen_info();
bool selected_image(Image& result);
}
