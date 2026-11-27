#include "PhotoStorage.hpp"

#include "LocalCamera.hpp"
#include "bsp/m5stack_core_s3.h"
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "src/display/lv_display_private.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <unistd.h>

namespace photo_storage {
namespace {
constexpr uint32_t kWidth = 320;
constexpr uint32_t kHeight = 240;
constexpr size_t kPixels = kWidth * kHeight;
constexpr size_t kImageBytes = sizeof(uint16_t) * kPixels;
constexpr size_t kFilenameCapacity = sizeof("IMG00000.BMP");
constexpr uint32_t kHeaderBytes = 66;
constexpr uint32_t kCardPowerSettleMs = 60;
constexpr int64_t kWriteBudgetUs = 4250000;
constexpr size_t kChunk = 4096;
static_assert(std::endian::native == std::endian::little);
static_assert(kWidth * sizeof(uint16_t) % 4 == 0);
static_assert(BSP_LCD_DC == BSP_SD_SPI_MISO);

class DisplayBusLock {
 public:
  esp_err_t open() {
    locked = bsp_display_lock(150);
    if (!locked) return ESP_ERR_TIMEOUT;

    // D/C and SD MISO share GPIO 35. Drain the pending DMA transfer and
    // release the pin before powering the card. New flushes stay paused.
    const auto* display = lv_display_get_default();
    for (unsigned tick = 0; display && display->flushing && tick < 8; ++tick)
      vTaskDelay(1);
    if (!display || display->flushing)
      return ESP_ERR_TIMEOUT;
    gpio_io_config_t original{};
    ESP_RETURN_ON_ERROR(gpio_get_io_config(BSP_LCD_DC, &original), "PhotoSD",
                        "Could not read the shared LCD/SD pin configuration");
    if (gpio_set_level(BSP_SD_SPI_CS, 1) != ESP_OK ||
        gpio_set_direction(BSP_SD_SPI_CS, GPIO_MODE_OUTPUT) != ESP_OK)
      return ESP_ERR_INVALID_STATE;
    if (gpio_set_direction(BSP_LCD_DC, GPIO_MODE_INPUT) != ESP_OK)
      return ESP_ERR_INVALID_STATE;
    pin_released = true;
    restore_pullup = original.pu;
    if (gpio_pullup_en(BSP_LCD_DC) != ESP_OK)
      return ESP_ERR_INVALID_STATE;
    const auto power = bsp_feature_enable(BSP_FEATURE_SD, true);
    if (power == ESP_OK)
      vTaskDelay(pdMS_TO_TICKS(kCardPowerSettleMs));
    return power;
  }

  ~DisplayBusLock() {
    if (pin_released) {
      bsp_feature_enable(BSP_FEATURE_SD, false);
      if (!restore_pullup) gpio_pullup_dis(BSP_LCD_DC);
      gpio_set_direction(BSP_LCD_DC, GPIO_MODE_OUTPUT);
    }
    if (locked) bsp_display_unlock();
  }

 private:
  bool locked = false;
  bool pin_released = false;
  bool restore_pullup = false;
};

using BmpHeader = std::array<uint8_t, kHeaderBytes>;

constexpr void put_u16(BmpHeader& header, size_t offset, uint16_t value) {
  header[offset] = static_cast<uint8_t>(value);
  header[offset + 1] = static_cast<uint8_t>(value >> 8);
}

constexpr void put_u32(BmpHeader& header, size_t offset, uint32_t value) {
  put_u16(header, offset, static_cast<uint16_t>(value));
  put_u16(header, offset + 2, static_cast<uint16_t>(value >> 16));
}

constexpr BmpHeader make_header() {
  BmpHeader header{};
  header[0] = 'B';
  header[1] = 'M';
  put_u32(header, 2, kHeaderBytes + kImageBytes);
  put_u32(header, 10, kHeaderBytes);
  put_u32(header, 14, 40);  // BITMAPINFOHEADER size
  put_u32(header, 18, kWidth);
  put_u32(header, 22, -kHeight);  // Top-down rows
  put_u16(header, 26, 1);  // Color planes
  put_u16(header, 28, 16);
  put_u32(header, 30, 3);  // BI_BITFIELDS
  put_u32(header, 34, kImageBytes);
  put_u32(header, 54, 0xF800);  // Red
  put_u32(header, 58, 0x07E0);  // Green
  put_u32(header, 62, 0x001F);  // Blue
  return header;
}
constexpr auto kHeader = make_header();

struct PendingSave {
  const uint16_t* pixels;
  int64_t deadline_us;
  char filename[kFilenameCapacity]{};
};

esp_err_t write_bytes(int fd, const uint8_t* data, size_t size, int64_t deadline_us) {
  while (size != 0) {
    if (esp_timer_get_time() >= deadline_us) return ESP_ERR_TIMEOUT;
    const auto count = write(fd, data, std::min(size, kChunk));
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) return ESP_FAIL;
    data += count;
    size -= static_cast<size_t>(count);
  }
  return ESP_OK;
}

esp_err_t save_mounted(const char* root, void* context) {
  auto& save = *static_cast<PendingSave*>(context);
  char full_path[sizeof(BSP_SD_MOUNT_POINT) + kFilenameCapacity]{};
  int fd = -1;

  constexpr unsigned kNames = 100000;
  const auto first_name = esp_random() % kNames;
  for (unsigned i = 0; i < 24; ++i) {
    if (esp_timer_get_time() >= save.deadline_us) return ESP_ERR_TIMEOUT;
    const unsigned sequence = (first_name + i) % kNames;
    std::snprintf(save.filename, sizeof(save.filename), "IMG%05u.BMP", sequence);
    std::snprintf(full_path, sizeof(full_path), "%s/%s", root, save.filename);
    fd = open(full_path, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd >= 0) break;
    if (errno != EEXIST) return ESP_FAIL;
  }
  if (fd < 0) return ESP_ERR_INVALID_STATE;

  auto result = write_bytes(fd, kHeader.data(), kHeader.size(), save.deadline_us);
  if (result == ESP_OK) {
    const auto* bytes = reinterpret_cast<const uint8_t*>(save.pixels);
    result = write_bytes(fd, bytes, kImageBytes, save.deadline_us);
  }
  const auto closed = close(fd);
  if (result != ESP_OK || closed != 0) {
    unlink(full_path);  // Remove only our exclusively-created file.
    return result != ESP_OK ? result : ESP_FAIL;
  }
  return ESP_OK;
}
}  // namespace

esp_err_t with_card(CardOperation operation, void* context) {
  if (!operation) return ESP_ERR_INVALID_ARG;
  DisplayBusLock bus;
  const auto ready = bus.open();
  if (ready != ESP_OK) return ready;

  sdmmc_host_t host = SDSPI_HOST_DEFAULT();
  host.slot = BSP_SDSPI_HOST;
  host.command_timeout_ms = 600;
  sdspi_device_config_t slot{};
  bsp_sdcard_sdspi_get_slot(BSP_SDSPI_HOST, &slot);
  esp_vfs_fat_sdmmc_mount_config_t mount{};
  mount.format_if_mount_failed = false;
  mount.max_files = 3;

  sdmmc_card_t* card = nullptr;
  // Use the existing SPI host without asking the BSP to deinit it on unmount.
  const auto mounted = esp_vfs_fat_sdspi_mount(BSP_SD_MOUNT_POINT, &host, &slot,
                                                &mount, &card);
  if (mounted != ESP_OK) {
    ESP_LOGW("PhotoSD", "microSD initialization or mount failed: %s",
             esp_err_to_name(mounted));
    return mounted == ESP_ERR_TIMEOUT ? ESP_ERR_NOT_FOUND : mounted;
  }
  ESP_LOGI("PhotoSD", "microSD mounted");

  const auto result = operation(BSP_SD_MOUNT_POINT, context);
  const auto unmounted = esp_vfs_fat_sdcard_unmount(BSP_SD_MOUNT_POINT, card);
  if (result != ESP_OK) return result;
  return unmounted != ESP_OK ? ESP_ERR_INVALID_STATE : ESP_OK;
}

esp_err_t save_latest(char* filename, size_t capacity) {
  if (!filename || capacity < kFilenameCapacity) return ESP_ERR_INVALID_ARG;
  filename[0] = '\0';
  const int64_t deadline = esp_timer_get_time() + kWriteBudgetUs;
  using Snapshot = std::unique_ptr<uint16_t, decltype(&heap_caps_free)>;
  Snapshot snapshot(static_cast<uint16_t*>(
                        heap_caps_malloc(kImageBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)),
                    heap_caps_free);
  if (!snapshot) return ESP_ERR_NO_MEM;
  if (!local_camera::latest_photo(snapshot.get(), kPixels))
    return ESP_ERR_NOT_FOUND;

  PendingSave pending{snapshot.get(), deadline};
  const auto result = with_card(save_mounted, &pending);
  if (result == ESP_OK)
    std::memcpy(filename, pending.filename, kFilenameCapacity);
  return result;
}
}
