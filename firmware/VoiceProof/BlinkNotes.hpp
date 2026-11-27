#pragma once

#include <cstddef>
#include "esp_err.h"

namespace blink_notes {

inline constexpr size_t MaxNoteBytes = 160;

// Call from a worker task. Notes are saved only by an explicit save request.
esp_err_t save(const char* note);
// Return newest notes first. ESP_ERR_NOT_FINISHED means there are no notes.
esp_err_t recall(char* output, size_t capacity);

}  // namespace blink_notes
