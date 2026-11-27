#include "LocalCamera.hpp"

#include "LiveFonts.h"
#include "bsp/m5stack_core_s3.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_video_device.h"
#include "esp_video_init.h"
#include "esp_video_ioctl.h"
#include "freertos/semphr.h"
#include "src/misc/cache/instance/lv_image_cache.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace local_camera {
namespace {
constexpr int kWidth = 320;
constexpr int kHeight = 240;
constexpr size_t kFrameBytes = kWidth * kHeight * 2;
constexpr int kDriverFrames = 2;
constexpr int kSlots = 2;
constexpr int64_t kFrameIntervalUs = 140000;
constexpr int64_t kSecondUs = 1000000;
constexpr int64_t kCaptureDeadlineUs = 4600000;

// The worker owns the camera. The main task only posts a preview generation
// and a capture request. No frames leave the device.
std::atomic<uint32_t> requested_generation{0};
std::atomic<uint32_t> review_generation{0};
std::atomic<uint32_t> failed_generation{0};
std::atomic<uint32_t> capture_generation{0};
std::atomic<uint32_t> shot_deadline_ms{0};
std::atomic<uint32_t> photo_version{0};
std::atomic<uint32_t> capture_token{0}, last_token{0};
std::atomic<bool> ready_to_capture{false};
SemaphoreHandle_t photo_mutex = nullptr;
uint8_t* last_photo = nullptr;
TaskHandle_t worker_task = nullptr;

enum class FrameState { Free, Writing, Ready, Displayed };
struct Frame {
  uint8_t* pixels = nullptr;
  FrameState state = FrameState::Free;
  uint32_t generation = 0;
  bool photo = false;
  lv_image_dsc_t descriptor{};
};
Frame frames[kSlots];
portMUX_TYPE frame_lock = portMUX_INITIALIZER_UNLOCKED;

lv_obj_t* image = nullptr;
lv_obj_t* status_label = nullptr;
bool visible = false;
std::atomic<bool> pending_capture{false};
bool reviewing = false;
bool opening_review = false;
bool preview_frame_seen = false;
uint32_t generation_counter = 0;
uint32_t generation = 0;
int displayed = -1;
int previous_count = 0;
int64_t countdown_end_us = 0;
int64_t shot_deadline_us = 0;

void status(const char* message) {
  if (std::strcmp(lv_label_get_text(status_label), message) != 0) {
    lv_label_set_text(status_label, message);
    ESP_LOGI("LocalCamera", "%s", message);
  }
}

void release_frame(int index) {
  if (index < 0) return;
  portENTER_CRITICAL(&frame_lock);
  frames[index].state = FrameState::Free;
  portEXIT_CRITICAL(&frame_lock);
}

int claim_frame(bool photo) {
  int slot = -1;
  portENTER_CRITICAL(&frame_lock);
  for (int i = 0; i < kSlots; ++i) {
    if (frames[i].state == FrameState::Free) {
      slot = i;
      break;
    }
    if (photo && frames[i].state == FrameState::Ready) slot = i;
  }
  if (slot >= 0) frames[slot].state = FrameState::Writing;
  portEXIT_CRITICAL(&frame_lock);
  return slot;
}

uint16_t read_sensor_pixel(const uint8_t* source) {
  return uint16_t(source[0]) << 8 | source[1];
}

void render_sensor_frame(const uint8_t* raw, uint16_t* target) {
  constexpr int offsets[] = {-kWidth, -1, 1, kWidth};
  for (int y = 0; y < kHeight; ++y) {
    for (int x = 0; x < kWidth; ++x) {
      const int index = y * kWidth + x;
      const uint16_t center = read_sensor_pixel(raw + 2 * index);
      if (x == 0 || x == kWidth - 1 || y == 0 || y == kHeight - 1) {
        target[index] = center;
        continue;
      }
      const int cr = center >> 11;
      const int cg = (center >> 5) & 63;
      const int cb = center & 31;
      int red = 2 * cr, green = 2 * cg, blue = 2 * cb, weight = 2;
      // Smooth similar neighboring colors and leave stronger edges alone.
      for (const int offset : offsets) {
        const uint16_t pixel = read_sensor_pixel(raw + 2 * (index + offset));
        const int r = pixel >> 11;
        const int g = (pixel >> 5) & 63;
        const int b = pixel & 31;
        if (std::abs(r - cr) + std::abs(g - cg) / 2 + std::abs(b - cb) > 10)
          continue;
        red += r;
        green += g;
        blue += b;
        ++weight;
      }
      const int round = weight / 2;
      target[index] = uint16_t(((red + round) / weight) << 11 |
                               ((green + round) / weight) << 5 |
                                (blue + round) / weight);
    }
  }
}

bool publish(const uint8_t* raw, uint32_t stream, bool photo) {
  const uint32_t token = photo ? capture_token.load() : 0;
  const int slot = claim_frame(photo);
  if (slot < 0) return false;
  auto& frame = frames[slot];
  // GC0308 supplies big-endian RGB565. The display uses native RGB565.
  render_sensor_frame(raw, reinterpret_cast<uint16_t*>(frame.pixels));
  uint8_t* photo_copy = nullptr;
  if (photo) {
    photo_copy = static_cast<uint8_t*>(heap_caps_aligned_alloc(
        16, kFrameBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (photo_copy) std::memcpy(photo_copy, frame.pixels, kFrameBytes);
    if (!photo_copy || !photo_mutex ||
        xSemaphoreTake(photo_mutex, pdMS_TO_TICKS(120)) != pdTRUE) {
      free(photo_copy);
      release_frame(slot);
      return false;
    }
  }
  const uint32_t now_ms = esp_timer_get_time() / 1000;
  const bool before_deadline =
      static_cast<int32_t>(shot_deadline_ms.load() - now_ms) > 0;
  portENTER_CRITICAL(&frame_lock);
  uint32_t request = stream;
  const bool current = requested_generation.load() == stream &&
                       (!photo ||
                        (before_deadline && capture_token.load() == token &&
                         capture_generation.compare_exchange_strong(request, 0)));
  if (current && photo) {
    auto* old_photo = last_photo;
    last_photo = photo_copy;
    photo_copy = old_photo;
    // Publish the version after both the capture and the saved copy exist.
    uint32_t next = photo_version.load(std::memory_order_relaxed) + 1;
    last_token.store(token);
    photo_version.store(next ? next : 1, std::memory_order_release);
  }
  frame.generation = stream;
  frame.photo = photo;
  frame.state = current ? FrameState::Ready : FrameState::Free;
  portEXIT_CRITICAL(&frame_lock);
  if (photo) {
    xSemaphoreGive(photo_mutex);
    free(photo_copy);
  }
  return current;
}

bool publish_review(uint32_t review) {
  const int slot = claim_frame(false);
  if (slot < 0) return false;
  auto& frame = frames[slot];
  if (!latest_photo(reinterpret_cast<uint16_t*>(frame.pixels),
                    kWidth * kHeight)) {
    release_frame(slot);
    return false;
  }
  portENTER_CRITICAL(&frame_lock);
  const bool current = review_generation.load() == review;
  frame.generation = review;
  frame.photo = true;
  frame.state = current ? FrameState::Ready : FrameState::Free;
  portEXIT_CRITICAL(&frame_lock);
  return current;
}

struct VideoDevice {
  int fd = -1;
  bool stream_on = false;
  bool powered = false;
  bool initialized = false;
  const uint8_t* mapped[kDriverFrames]{};

  bool open_camera() {
    powered = true;  // Disable power even if initialization fails partway.
    const bsp_camera_cfg_t config{};
    if (bsp_camera_start(&config) != ESP_OK) return false;
    initialized = true;
    fd = ::open(BSP_CAMERA_DEVICE, O_RDWR);
    if (fd < 0) return false;
    v4l2_format format{};
    format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(fd, VIDIOC_G_FMT, &format) != 0 ||
        format.fmt.pix.width != kWidth || format.fmt.pix.height != kHeight ||
        format.fmt.pix.pixelformat != V4L2_PIX_FMT_RGB565X) return false;
    timeval timeout{0, 250000};
    if (ioctl(fd, VIDIOC_S_DQBUF_TIMEOUT, &timeout) != 0) return false;
    v4l2_requestbuffers request{};
    request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    request.memory = V4L2_MEMORY_MMAP;
    request.count = kDriverFrames;
    if (ioctl(fd, VIDIOC_REQBUFS, &request) != 0 ||
        request.count != kDriverFrames) return false;
    for (int i = 0; i < kDriverFrames; ++i) {
      v4l2_buffer buffer = capture_buffer();
      buffer.index = i;
      if (ioctl(fd, VIDIOC_QUERYBUF, &buffer) != 0 ||
          buffer.length != kFrameBytes) return false;
      const auto* frame = static_cast<const uint8_t*>(
          mmap(nullptr, buffer.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
               buffer.m.offset));
      if (frame == MAP_FAILED || ioctl(fd, VIDIOC_QBUF, &buffer) != 0) {
        return false;
      }
      mapped[i] = frame;
    }
    v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    stream_on = ioctl(fd, VIDIOC_STREAMON, &type) == 0;
    return stream_on;
  }

  static v4l2_buffer capture_buffer() {
    v4l2_buffer buffer{};
    buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buffer.memory = V4L2_MEMORY_MMAP;
    return buffer;
  }

  ~VideoDevice() {
    if (fd >= 0) {
      v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      if (stream_on) ioctl(fd, VIDIOC_STREAMOFF, &type);
      ::close(fd);  // The video driver owns its mapped frame memory.
    }
    if (initialized) esp_video_deinit();
    if (powered) bsp_feature_enable(BSP_FEATURE_CAMERA, false);
  }
};

bool buffer_memory_ready() {
  for (auto& frame : frames) {
    if (!frame.pixels) {
      frame.pixels = static_cast<uint8_t*>(heap_caps_aligned_alloc(
          16, kFrameBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
      if (!frame.pixels) return false;
    }
  }
  return true;
}

bool run_stream(uint32_t stream) {
  VideoDevice camera;
  if (!buffer_memory_ready() || !camera.open_camera()) return false;
  unsigned warm_frames = 8;
  unsigned capture_discard = kDriverFrames;
  int64_t last_preview_us = 0;
  int failures = 0;
  while (requested_generation.load() == stream) {
    v4l2_buffer buffer = VideoDevice::capture_buffer();
    if (ioctl(camera.fd, VIDIOC_DQBUF, &buffer) != 0) {
      if (++failures >= 4) return false;
      vTaskDelay(1);
      continue;
    }
    if (buffer.index >= kDriverFrames) return false;
    const bool valid = buffer.bytesused == kFrameBytes &&
                       !(buffer.flags & V4L2_BUF_FLAG_ERROR);
    if (valid) failures = 0;
    else if (++failures >= 4) return false;
    bool captured = false;
    if (valid && !warm_frames) {
      const bool requested = capture_generation.load() == stream;
      const int64_t now_us = esp_timer_get_time();
      if (requested && capture_discard == 0) {
        captured = publish(camera.mapped[buffer.index], stream, true);
      } else {
        if (requested) --capture_discard;
        if (now_us - last_preview_us >= kFrameIntervalUs &&
            publish(camera.mapped[buffer.index], stream, false)) {
          last_preview_us = now_us;
        }
      }
    }
    if (valid && warm_frames) --warm_frames;
    if (captured) return true;  // Freeze the actual still and power camera down.
    if (ioctl(camera.fd, VIDIOC_QBUF, &buffer) != 0) return false;
    vTaskDelay(1);
  }
  return true;
}

void camera_worker(void*) {
  uint32_t handled = 0;
  for (;;) {
    const uint32_t review = review_generation.load();
    const uint32_t requested = requested_generation.load();
    if (review != 0 && review != handled) {
      handled = review;
      if (!publish_review(review)) failed_generation.store(review);
    } else if (requested != 0 && requested != handled) {
      handled = requested;
      if (!run_stream(requested)) failed_generation.store(requested);
      ESP_LOGI("LocalCamera", "Camera worker stack headroom=%u",
               unsigned(uxTaskGetStackHighWaterMark(nullptr)));
    }
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  }
}

void notify_worker() {
  if (worker_task) xTaskNotifyGive(worker_task);
}

bool start_preview() {
  if (!worker_task &&
      xTaskCreatePinnedToCore(camera_worker, "local_camera", 6144, nullptr, 2,
                             &worker_task, 1) != pdPASS) {
    status("Camera unavailable");
    return false;
  }
  generation = ++generation_counter;
  if (generation == 0) generation = ++generation_counter;
  ready_to_capture.store(false);
  opening_review = false;
  preview_frame_seen = false;
  reviewing = false;
  capture_generation.store(0);
  review_generation.store(0);
  requested_generation.store(generation);
  notify_worker();
  return true;
}

void clear_capture() {
  pending_capture = false;
  previous_count = 0;
  countdown_end_us = 0;
  shot_deadline_us = 0;
  capture_generation.store(0);
}

void clear_preview() {
  if (displayed >= 0) {
    lv_image_set_src(image, nullptr);
    lv_image_cache_drop(&frames[displayed].descriptor);
  }
  portENTER_CRITICAL(&frame_lock);
  for (auto& frame : frames) {
    if (frame.state != FrameState::Writing) frame.state = FrameState::Free;
  }
  portEXIT_CRITICAL(&frame_lock);
  displayed = -1;
  ready_to_capture.store(false);
  preview_frame_seen = false;
  reviewing = false;
  opening_review = false;
}

void receive_frame() {
  int next = -1;
  portENTER_CRITICAL(&frame_lock);
  for (int i = 0; i < kSlots; ++i) {
    if (frames[i].state != FrameState::Ready) continue;
    if (frames[i].generation != generation) {
      frames[i].state = FrameState::Free;
      continue;
    }
    frames[i].state = FrameState::Displayed;
    next = i;
    break;
  }
  portEXIT_CRITICAL(&frame_lock);
  if (next < 0) return;
  auto& frame = frames[next];
  frame.descriptor.data = frame.pixels;
  lv_image_cache_drop(&frame.descriptor);
  lv_image_set_src(image, &frame.descriptor);
  lv_obj_invalidate(image);
  release_frame(displayed);
  displayed = next;
  preview_frame_seen = true;
  if (frame.photo) {
    reviewing = true;
    opening_review = false;
    ready_to_capture.store(false);
    clear_capture();
  } else if (!pending_capture) {
    ready_to_capture.store(true);
  }
}
}  // namespace

void init(lv_obj_t* parent) {
  photo_mutex = xSemaphoreCreateMutex();
  image = lv_image_create(parent);
  lv_obj_set_size(image, kWidth, kHeight);
  lv_obj_set_pos(image, 0, 0);
  lv_obj_set_clickable(image, false);
  lv_obj_set_hidden(image, true);
  for (auto& frame : frames) {
    frame.descriptor.header.magic = LV_IMAGE_HEADER_MAGIC;
    frame.descriptor.header.cf = LV_COLOR_FORMAT_RGB565;
    frame.descriptor.header.w = kWidth;
    frame.descriptor.header.h = kHeight;
    frame.descriptor.header.stride = kWidth * 2;
    frame.descriptor.data_size = kFrameBytes;
  }
  status_label = lv_label_create(parent);
  lv_obj_set_pos(status_label, 88, 8);
  lv_obj_set_width(status_label, 224);
  lv_obj_set_style_pad_all(status_label, 6, 0);
  lv_obj_set_style_radius(status_label, 8, 0);
  lv_obj_set_style_bg_opa(status_label, LV_OPA_80, 0);
  lv_obj_set_style_bg_color(status_label, lv_color_black(), 0);
  lv_obj_set_style_text_color(status_label, lv_color_white(), 0);
  lv_obj_set_style_text_align(status_label, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_font(status_label, &live_font_18, 0);
  lv_label_set_long_mode(status_label, LV_LABEL_LONG_CLIP);
  lv_obj_set_hidden(status_label, true);
}

void show(bool next_visible, bool preview) {
  if (visible == next_visible) return;
  visible = next_visible;
  lv_obj_set_hidden(image, !visible);
  lv_obj_set_hidden(status_label, !visible);
  if (visible) {
    // The launcher keeps its own Back, Shutter and Blink objects above these.
    lv_obj_move_foreground(image);
    lv_obj_move_foreground(status_label);
    if (preview) {
      status("Starting camera");
      start_preview();
    }
    return;
  }
  requested_generation.store(0);
  review_generation.store(0);
  notify_worker();
  clear_capture();
  clear_preview();
  generation = 0;
}

bool queue_photo(uint32_t token) {
  if (!visible || !photo_mutex || pending_capture) return false;
  if (reviewing || opening_review || !generation ||
      failed_generation.load() == generation) {
    if (!start_preview()) return false;
  }
  capture_token.store(token);
  pending_capture = true;
  ready_to_capture.store(false);
  shot_deadline_us = esp_timer_get_time() + kCaptureDeadlineUs;
  shot_deadline_ms.store(shot_deadline_us / 1000);
  return true;
}

bool can_cancel_photo() {
  return pending_capture.load() && previous_count != -1;
}

void cancel_photo() {
  if (!can_cancel_photo()) return;
  clear_capture();
  status("Photo canceled");
}

void cancel_tagged_photo(uint32_t token) {
  if (!token || token != capture_token.load() || !pending_capture) return;
  portENTER_CRITICAL(&frame_lock);
  capture_generation.store(0);
  portEXIT_CRITICAL(&frame_lock);
  clear_capture();
  status("Photo canceled");
}

bool resume_preview() {
  if (!visible || pending_capture) return false;
  if (!reviewing && !opening_review && generation &&
      failed_generation.load() != generation) return true;
  clear_preview();
  status("Starting camera");
  return start_preview();
}

bool show_last_photo() {
  if (!visible || !has_photo() || !worker_task || pending_capture) return false;
  requested_generation.store(0);
  clear_preview();
  generation = ++generation_counter;
  if (generation == 0) generation = ++generation_counter;
  opening_review = true;
  review_generation.store(generation);
  status("Opening last photo");
  notify_worker();
  return true;
}

void update(int64_t now_us, bool) {
  if (!visible) return;
  receive_frame();
  if (generation && failed_generation.load() == generation) {
    ready_to_capture.store(false);
    clear_capture();
    status("Camera error - retry");
    return;
  }
  if (reviewing) {
    status(review_generation.load() == generation ? "Gallery: Last photo"
                                                   : "Photo captured");
    return;
  }
  if (!pending_capture) {
    if (preview_frame_seen) status("Ready to take photo");
    return;
  }
  if (now_us >= shot_deadline_us) {
    requested_generation.store(0);
    notify_worker();
    failed_generation.store(generation);
    clear_capture();
    status("Capture failed - retry");
    return;
  }
  if (previous_count == -1) return;
  if (!preview_frame_seen) {
    status("Starting camera");
    return;
  }
  if (!countdown_end_us) countdown_end_us = now_us + 3 * kSecondUs;
  if (now_us >= countdown_end_us) {
    previous_count = -1;
    capture_generation.store(generation);
    status("Capturing");
    return;
  }
  const int number = (countdown_end_us - now_us + kSecondUs - 1) / kSecondUs;
  if (number != previous_count) {
    previous_count = number;
    char text[32];
    std::snprintf(text, sizeof(text), "Photo in %d", number);
    status(text);
  }
}

bool showing_captured_photo() {
  return visible && reviewing;
}

const char* screen_status() {
  // This label contains fixed app statuses and the shutter countdown.
  return lv_label_get_text(status_label);
}

bool ready() {
  return ready_to_capture.load();
}

bool busy() {
  return pending_capture.load();
}

bool has_photo() {
  return completed_photo() != 0;
}

uint32_t completed_photo() {
  return photo_version.load(std::memory_order_acquire);
}

uint32_t completed_token() { return last_token.load(); }

bool latest_photo(uint16_t* destination, size_t pixels, uint32_t token) {
  if (!destination || pixels < kWidth * kHeight || !photo_mutex || !has_photo() ||
      xSemaphoreTake(photo_mutex, pdMS_TO_TICKS(120)) != pdTRUE) return false;
  const bool matches = !token || token == last_token.load();
  if (matches) std::memcpy(destination, last_photo, kFrameBytes);
  xSemaphoreGive(photo_mutex);
  return matches;
}
bool latest_thumbnail(uint16_t* destination, int width, int height) {
  if (!destination || width < 1 || height < 1 || width > kWidth || height > kHeight ||
      !photo_mutex || !has_photo() || xSemaphoreTake(photo_mutex, 0) != pdTRUE)
    return false;
  const auto* source = reinterpret_cast<const uint16_t*>(last_photo);
  for (int y = 0; y < height; ++y) {
    const auto* row = source + (y * kHeight / height) * kWidth;
    for (int x = 0; x < width; ++x) destination[y * width + x] = row[x * kWidth / width];
  }
  xSemaphoreGive(photo_mutex);
  return true;
}
}  // namespace local_camera
