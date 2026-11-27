#pragma once

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace blink_events {

enum class Kind : uint8_t { Boot = 0, Wifi = 1, Live = 2, Audio = 3 };

struct Event {
  uint32_t sequence;
  uint32_t ms;
  Kind kind;
  int32_t code;
};

inline constexpr unsigned Capacity = 32;
inline Event events[Capacity]{};
inline uint32_t count = 0;
inline portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;

inline void record(Kind kind, int32_t code) {
  const auto ms = static_cast<uint32_t>(esp_timer_get_time() / 1000);
  portENTER_CRITICAL(&lock);
  events[count % Capacity] = {count, ms, kind, code};
  ++count;
  portEXIT_CRITICAL(&lock);
}

inline void export_usb() {
  Event snapshot[Capacity];
  portENTER_CRITICAL(&lock);
  const uint32_t end = count;
  std::memcpy(snapshot, events, sizeof(snapshot));
  portEXIT_CRITICAL(&lock);
  const auto size = end < Capacity ? end : Capacity;
  uint32_t checksum = 2166136261u;
  unsigned length = 0;
  for (uint32_t i = end - size; i != end; ++i) {
    const auto &event = snapshot[i % Capacity];
    char line[80];
    const int bytes = std::snprintf(line, sizeof(line), "%lu %lu %u %ld\n",
        static_cast<unsigned long>(event.sequence), static_cast<unsigned long>(event.ms),
        static_cast<unsigned>(event.kind), static_cast<long>(event.code));
    for (int j = 0; j < bytes; ++j) {
      checksum ^= static_cast<uint8_t>(line[j]);
      checksum *= 16777619u;
    }
    length += static_cast<unsigned>(bytes);
    std::printf("BLINK_EVENT %s", line);
  }
  std::printf("BLINK_EVENT_END count=%u bytes=%u checksum=%08lx\n",
              unsigned(size), length, static_cast<unsigned long>(checksum));
}

} // namespace blink_events
