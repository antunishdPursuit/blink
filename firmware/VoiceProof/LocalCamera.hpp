#pragma once

#include <cstddef>
#include <cstdint>
#include "lvgl.h"

namespace local_camera {
// These functions run on the UI task with its LVGL lock held.
void init(lv_obj_t* parent);
void show(bool visible, bool preview = true);
bool queue_photo(uint32_t token = 0);
void cancel_tagged_photo(uint32_t token);
bool can_cancel_photo();
void cancel_photo();
void update(int64_t now_us, bool voice_busy);
bool resume_preview();
bool show_last_photo();
bool showing_captured_photo();
const char* screen_status();

// Worker-safe status and snapshot access. Photos are native-endian RGB565 in
// screen row order (320 x 240), copied under a separate photo mutex.
bool ready();
bool busy();
bool has_photo();
uint32_t completed_photo();
bool latest_photo(uint16_t* destination, size_t pixels, uint32_t token = 0);
uint32_t completed_token();
// Copy a reduced-size view without waiting for the camera worker.
bool latest_thumbnail(uint16_t* destination, int width, int height);
}
