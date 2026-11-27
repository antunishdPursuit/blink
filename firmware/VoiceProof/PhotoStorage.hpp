#pragma once

#include <cstddef>
#include "esp_err.h"

namespace photo_storage {
// Run a bounded filesystem operation on a worker task. The operation must
// close its files before returning and must not call LVGL or with_card().
using CardOperation = esp_err_t (*)(const char* root, void* context);
esp_err_t with_card(CardOperation operation, void* context);

// Save the latest confirmed camera capture as a new 320x240 RGB565 BMP.
// On success, filename receives an 8.3 basename, excluding the mount path.
esp_err_t save_latest(char* filename, size_t capacity);
}
