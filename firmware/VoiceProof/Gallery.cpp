#include "Gallery.hpp"

#include "LiveFonts.h"
#include "LocalCamera.hpp"
#include "esp_heap_caps.h"
#include "src/misc/cache/instance/lv_image_cache.h"

#include <cstring>
#include <iterator>

extern "C" {
extern const uint8_t gallery_blink[] asm("_binary_gallery_blink_rgb565_start");
extern const uint8_t gallery_poses[] asm("_binary_gallery_poses_rgb565_start");
}

namespace gallery {
namespace {
constexpr int kViewWidth = 304;
constexpr int kViewHeight = 108;
constexpr int kThumbWidth = 144;
constexpr int kThumbHeight = kViewHeight;

struct Sample {
  const char* title;
  const uint8_t* pixels;
  lv_image_dsc_t image{};
};
Sample samples[] = {
                    {"Blink options", gallery_blink},
                    {"Blink poses", gallery_poses}};
constexpr int kSampleCount = std::size(samples);

// The samples reference flash. Only the latest in-memory photo needs a thumbnail.
void (*show_full_size)() = nullptr;
uint16_t* thumbnail_pixels = nullptr;
lv_image_dsc_t photo_descriptor{};
uint32_t shown_version = 0;
lv_obj_t *page = nullptr, *image = nullptr, *title = nullptr, *subtitle = nullptr;
lv_obj_t* message = nullptr;
bool visible = false;
int selected = 0;

void set_text(lv_obj_t* label, const char* value) {
  if (std::strcmp(lv_label_get_text(label), value) != 0) {
    lv_label_set_text(label, value);
  }
}

void set_message(const char* value) {
  set_text(message, value);
  lv_obj_set_hidden(message, false);
  lv_obj_set_hidden(image, true);
}

void set_image(const lv_image_dsc_t* descriptor) {
  lv_image_set_src(image, descriptor);
  lv_obj_set_hidden(image, false);
  lv_obj_set_hidden(message, true);
  lv_obj_invalidate(image);
}

void focus_sample(int index) {
  selected = index;
  lv_obj_set_x(image, 0);
  set_text(title, samples[index].title);
  set_text(subtitle, "Built-in sample");
  set_image(&samples[index].image);
}

void navigate(int direction) {
  const int total = kSampleCount + (local_camera::has_photo() ? 1 : 0);
  const int target = (selected + direction + total) % total;
  if (target < kSampleCount) focus_sample(target);
  else show_latest_capture();
}

lv_obj_t* label(lv_obj_t* parent, int x, int y, int width, uint32_t color,
                const char* value) {
  auto* object = lv_label_create(parent);
  lv_obj_set_pos(object, x, y);
  lv_obj_set_width(object, width);
  lv_obj_set_style_text_font(object, &live_font_16, 0);
  lv_obj_set_style_text_color(object, lv_color_hex(color), 0);
  lv_label_set_long_mode(object, LV_LABEL_LONG_CLIP);
  lv_label_set_text(object, value);
  return object;
}

void add_button(int x, const char* value, lv_event_cb_t action) {
  auto* button = lv_button_create(page);
  lv_obj_set_size(button, 56, 34);
  lv_obj_set_pos(button, x, 0);
  lv_obj_set_style_bg_color(button, lv_color_hex(0x172633), 0);
  lv_obj_set_style_radius(button, 8, 0);
  auto* text = label(button, 0, 0, LV_SIZE_CONTENT, 0xE5E9EB, value);
  lv_obj_center(text);
  lv_obj_add_event_cb(button, action, LV_EVENT_CLICKED, nullptr);
}

lv_image_dsc_t descriptor(const uint8_t* pixels, int width, int height) {
  lv_image_dsc_t result{};
  result.header.magic = LV_IMAGE_HEADER_MAGIC;
  result.header.cf = LV_COLOR_FORMAT_RGB565;
  result.header.w = width;
  result.header.h = height;
  result.header.stride = width * sizeof(uint16_t);
  result.data_size = width * height * sizeof(uint16_t);
  result.data = pixels;
  return result;
}
}  // namespace

void init(lv_obj_t* parent, void (*open_full_size)()) {
  show_full_size = open_full_size;
  page = lv_obj_create(parent);
  lv_obj_remove_style_all(page);
  lv_obj_set_pos(page, 8, 43);
  lv_obj_set_size(page, 304, 146);
  lv_obj_set_scrollable(page, false);
  lv_obj_set_clickable(page, false);
  title = label(page, 0, 0, 180, 0xE5E9EB, "");
  subtitle = label(page, 0, 18, 180, 0x9FADB5, "");
  image = lv_image_create(page);
  lv_obj_set_pos(image, 0, 38);
  lv_obj_set_clickable(image, true);
  lv_obj_add_event_cb(image, [](lv_event_t*) {
    if (selected == kSampleCount && show_full_size) show_full_size();
  }, LV_EVENT_CLICKED, nullptr);
  message = label(page, 0, 80, 304, 0x9FADB5, "");
  lv_obj_set_style_text_align(message, LV_TEXT_ALIGN_CENTER, 0);
  add_button(184, "Prev", [](lv_event_t*) { navigate(-1); });
  add_button(248, "Next", [](lv_event_t*) { navigate(1); });
  for (auto& sample : samples) sample.image = descriptor(sample.pixels, kViewWidth, kViewHeight);
  lv_obj_set_hidden(page, true);
}

void show(bool next_visible) {
  if (visible == next_visible) return;
  visible = next_visible;
  lv_obj_set_hidden(page, !visible);
  if (visible) focus_sample(0);
}

void update() {
  const auto version = local_camera::completed_photo();
  if (!visible || selected != kSampleCount || !version ||
      (version == shown_version && !lv_obj_has_flag(image, LV_OBJ_FLAG_HIDDEN)))
    return;
  if (!thumbnail_pixels) {
    thumbnail_pixels = static_cast<uint16_t*>(heap_caps_aligned_alloc(
        16, kThumbWidth * kThumbHeight * sizeof(uint16_t),
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!thumbnail_pixels) {
      set_message("Preview unavailable");
      return;
    }
    photo_descriptor = descriptor(reinterpret_cast<const uint8_t*>(thumbnail_pixels),
                                  kThumbWidth, kThumbHeight);
  }
  if (!local_camera::latest_thumbnail(thumbnail_pixels, kThumbWidth, kThumbHeight)) return;
  shown_version = version;
  lv_image_cache_drop(&photo_descriptor);
  lv_obj_set_x(image, (kViewWidth - kThumbWidth) / 2);
  set_image(&photo_descriptor);
}

bool show_latest_capture() {
  if (!visible || !local_camera::has_photo()) return false;
  selected = kSampleCount;
  set_text(title, "Last photo");
  set_text(subtitle, "In memory - tap to enlarge");
  set_message("Opening photo");
  update();
  return true;
}

ScreenInfo screen_info() {
  if (selected < kSampleCount)
    return {samples[selected].title, "Built-in sample", false};
  const bool can_enlarge = !lv_obj_has_flag(image, LV_OBJ_FLAG_HIDDEN);
  return {"Last photo", can_enlarge ? "In memory" : lv_label_get_text(message),
          can_enlarge};
}

bool selected_image(Image& result) {
  if (!visible || lv_obj_has_flag(image, LV_OBJ_FLAG_HIDDEN)) return false;
  result = selected < kSampleCount ? Image{samples[selected].pixels, kViewWidth, kViewHeight}
                                   : Image{};
  return true;
}
}  // namespace gallery
