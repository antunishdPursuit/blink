#include "VoiceMemo.hpp"
#include "Board.hpp"
#include "driver/usb_serial_jtag.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/idf_additions.h"

#include <algorithm>
#include <atomic>
#include <cstdio>

namespace voice_memo {
namespace {
constexpr size_t Rate = 24000;
constexpr size_t Limit = Rate * 10;
constexpr size_t Chunk = 480;
std::atomic<State> activity{State::Idle};
std::atomic<size_t> samples{0};
std::atomic<bool> stopped{false};
int16_t *clip = nullptr;

void run(void *) {
  const bool recording = activity.load() == State::Recording;
  auto result = board::audio_memo_open(recording);
  const bool opened = result == ESP_OK;
  if (opened && recording) samples = 0;
  const size_t limit = recording ? Limit : samples.load();
  for (size_t offset = 0; result == ESP_OK && !stopped.load() && offset < limit;) {
    const size_t count = std::min(Chunk, limit - offset);
    result = recording ? board::audio_read(nullptr, clip + offset, count)
                       : board::audio_memo_write(clip + offset, count);
    if (result == ESP_OK) {
      offset += count;
      if (recording) samples = offset;
    }
  }
  if (opened) board::audio_memo_close();
  activity = result == ESP_OK ? State::Idle : State::Error;
  vTaskDelete(nullptr);
}

esp_err_t start(State requested) {
  auto previous = activity.load();
  if ((previous != State::Idle && previous != State::Error) ||
      !activity.compare_exchange_strong(previous, requested)) return ESP_ERR_INVALID_STATE;
  if (!clip) {
    clip = static_cast<int16_t *>(heap_caps_malloc(
        Limit * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  }
  stopped = false;
  if (clip && xTaskCreate(run, "voice_memo", 6144, nullptr, 2, nullptr) == pdPASS)
    return ESP_OK;
  activity = State::Error;
  return ESP_ERR_NO_MEM;
}
}

State state() { return activity.load(); }
bool busy() {
  const auto value = state();
  return value == State::Recording || value == State::Playing || value == State::Exporting;
}
unsigned seconds() { return unsigned(samples.load() / Rate); }
bool has_clip() { return samples.load() != 0; }
esp_err_t record() { return start(State::Recording); }
esp_err_t play() { return has_clip() ? start(State::Playing) : ESP_ERR_NOT_FOUND; }
void stop() { stopped = true; }

esp_err_t export_usb() {
  auto previous = activity.load();
  if ((previous != State::Idle && previous != State::Error) ||
      !activity.compare_exchange_strong(previous, State::Exporting))
    return ESP_ERR_INVALID_STATE;
  const size_t bytes = samples.load() * sizeof(int16_t);
  if (!bytes) {
    activity = previous;
    return ESP_ERR_NOT_FOUND;
  }
  stopped = false;
  const int64_t deadline = esp_timer_get_time() + 80000000;
  const auto send = [deadline](const char *buffer, size_t size) {
    return !stopped.load() && esp_timer_get_time() < deadline &&
           usb_serial_jtag_write_bytes(buffer, size, pdMS_TO_TICKS(100)) == int(size);
  };
  char header[48];
  const int header_size = std::snprintf(header, sizeof(header), "\nMEMO_PCM16 24000 %u\n", unsigned(bytes));
  bool ok = send(header, header_size);
  constexpr char Hex[] = "0123456789abcdef";
  auto *pcm = reinterpret_cast<const uint8_t *>(clip);
  for (size_t offset = 0; ok && offset < bytes;) {
    char line[181];
    const size_t count = std::min<size_t>(90, bytes - offset);
    for (size_t i = 0; i < count; ++i) {
      const uint8_t value = pcm[offset + i];
      line[2 * i] = Hex[value >> 4];
      line[2 * i + 1] = Hex[value & 15];
    }
    line[2 * count] = '\n';
    ok = send(line, 2 * count + 1);
    offset += count;
  }
  if (ok) ok = send("MEMO_END\n", 9);
  activity = previous;
  return ok ? ESP_OK : ESP_ERR_TIMEOUT;
}
}
