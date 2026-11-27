#include "Blink.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

namespace blink {
namespace {

constexpr int64_t FrameUs = 40000;
constexpr int64_t BlinkPeriodUs = 5200000;
constexpr int64_t BlinkClosedUs = 160000;
constexpr int64_t IdleSwayUs = 960000;
constexpr int64_t PulsePeriodUs = 1200000;
constexpr int64_t RollUs = 850000;
constexpr int64_t JumpUs = 650000;
constexpr float IdleSlideDistance = 12.0f;
constexpr float Circle = 6.283185307f;
constexpr uint32_t Cyan = 0xff40e2f4;
constexpr uint32_t Ink = 0xff252237;
constexpr uint32_t Stem = 0xff81aa59;
constexpr uint32_t PotClay = 0xffe88d73;
constexpr uint32_t PotShade = 0xffb86068;
constexpr uint32_t PotLip = 0xffffb395;

struct Point {
  float x;
  float y;
};

constexpr Point Pot[] = {{-18, 0}, {18, 0}, {15, 20}, {11, 24},
                         {-11, 24}, {-15, 20}};
constexpr Point ShadedClay[] = {{12, 1}, {18, 0}, {15, 20}, {11, 24}, {7, 24}};
constexpr Point Lip[] = {{-18, -4}, {18, -4}, {21, -2}, {21, 2},
                         {18, 4}, {-18, 4}, {-21, 2}, {-21, -2}};
// Leaf outlines use the base of the stem as their origin.
constexpr Point LeftLeaf[] = {{0, -9}, {-9, -8}, {-17, -11}, {-22, -16},
                              {-24, -21}, {-15, -20}, {-7, -17}, {-2, -13}};
constexpr Point RightLeaf[] = {{2, -13}, {3, -19}, {10, -24}, {19, -26},
                               {26, -26}, {22, -20}, {16, -16}, {8, -13}};
constexpr Point Halo[] = {{-17, -28}, {17, -28}, {30, -15}, {30, 13},
                          {17, 27}, {-17, 27}, {-30, 13}, {-30, -15}};

struct Pixel {
  int x;
  int y;
};

struct Transform {
  float x;
  float y;
  float sine;
  float cosine;
  float height = 1.0f;

  Pixel pixel(Point point) const {
    point.y *= height;
    return {static_cast<int>(std::lround(x + point.x * cosine - point.y * sine)),
            static_cast<int>(std::lround(y + point.x * sine + point.y * cosine))};
  }
};

struct Pose {
  float x = 46, y = 36, angle = 0;
  float leafAngle = 0, leafHeight = 1;
};

lv_obj_t* canvas = nullptr;
void* buffer = nullptr;
lv_draw_buf_t drawBuffer{};
State lastState = State::Idle;
int64_t nextFrameUs = 0;
Motion motion = Motion::Roll;
int64_t motionStartUs = 0;
bool motionActive = false;
bool idleFrameValid = false;
bool idleEyesClosed = false;
uint32_t frames = 0;
uint32_t connectingFrames = 0;
uint32_t maxRenderUs = 0;
uint64_t totalRenderUs = 0;

void span(int x1, int x2, int y, uint32_t color) {
  if (y < 0 || y >= Height) return;
  x1 = std::max(x1, 0);
  x2 = std::min(x2, Width - 1);
  if (x2 < x1) return;
  auto* row = reinterpret_cast<uint32_t*>(drawBuffer.data + drawBuffer.header.stride * y);
  std::fill_n(row + x1, x2 - x1 + 1, color);
}

void disc(Pixel center, int radius, uint32_t color) {
  for (int y = -radius; y <= radius; ++y) {
    int halfWidth = radius;
    while (halfWidth * halfWidth + y * y > radius * radius) --halfWidth;
    span(center.x - halfWidth, center.x + halfWidth, center.y + y, color);
  }
}

void stroke(Pixel from, Pixel to, int radius, uint32_t color) {
  const int dx = std::abs(to.x - from.x);
  const int dy = -std::abs(to.y - from.y);
  const int xStep = from.x < to.x ? 1 : -1;
  const int yStep = from.y < to.y ? 1 : -1;
  int error = dx + dy;
  while (true) {
    disc(from, radius, color);
    if (from.x == to.x && from.y == to.y) return;
    const int step = error * 2;
    if (step >= dy) {
      error += dy;
      from.x += xStep;
    }
    if (step <= dx) {
      error += dx;
      from.y += yStep;
    }
  }
}

void drawPolygon(const Transform& transform, const Point* outline, int count,
                 uint32_t color) {
  // All of Sprout's convex outlines use at most eight points.
  struct Corner { int16_t x, y; };
  Corner corners[8];
  int upper = Height;
  int lower = -1;
  for (int i = 0; i < count; ++i) {
    const auto point = transform.pixel(outline[i]);
    corners[i] = {int16_t(point.x), int16_t(point.y)};
    upper = std::min(upper, point.y);
    lower = std::max(lower, point.y);
  }
  const int center = static_cast<int>(std::lround(transform.x));
  for (int y = upper; y < lower; ++y) {
    int left = Width;
    int right = -1;
    for (int i = 0, j = count - 1; i < count; j = i++) {
      Corner a = corners[j], b = corners[i];
      if (a.y > b.y) std::swap(a, b);
      if (y < a.y || y >= b.y) continue;
      const int dy = b.y - a.y;
      const int offset = (a.x - center) * dy + (y - a.y) * (b.x - a.x);
      const int half = dy / 2;
      const int x = center + (offset < 0 ? offset - half : offset + half) / dy;
      left = std::min(left, x);
      right = std::max(right, x);
    }
    span(left, right, y, color);
  }
}

template <size_t N>
void drawPolygon(const Transform& transform, const Point (&outline)[N], uint32_t color) {
  static_assert(N <= 8);
  drawPolygon(transform, outline, N, color);
}

void drawConnectingPulse(const Transform& transform, int64_t nowUs) {
  const float phase = static_cast<float>(nowUs % PulsePeriodUs) / PulsePeriodUs;
  const float pulse = 0.5f - 0.5f * std::cos(Circle * phase);
  const float scale = 1.04f + 0.17f * pulse;
  const auto alpha = static_cast<uint32_t>(190 - 138 * pulse);
  const uint32_t color = (alpha << 24) | (Cyan & 0x00ffffff);
  Pixel previous = transform.pixel({Halo[7].x * scale, Halo[7].y * scale});
  for (const auto& point : Halo) {
    const Pixel next = transform.pixel({point.x * scale, point.y * scale});
    stroke(previous, next, 1, color);
    previous = next;
  }
}

void drawLeaves(const Transform& pot, const Pose& pose) {
  const auto base = pot.pixel({0, -3});
  const float angle = pose.angle + pose.leafAngle;
  const Transform leaves{float(base.x), float(base.y), std::sin(angle),
                         std::cos(angle), pose.leafHeight};
  stroke(leaves.pixel({0, 0}), leaves.pixel({4, -17}), 1, Stem);
  drawPolygon(leaves, LeftLeaf, 0xff83c991);
  drawPolygon(leaves, RightLeaf, 0xffc0df72);
  stroke(leaves.pixel({-3, -10}), leaves.pixel({-18, -18}), 0, 0xffb3dba2);
  stroke(leaves.pixel({5, -15}), leaves.pixel({21, -24}), 0, 0xff90b85a);
}

void drawPot(const Transform& transform) {
  drawPolygon(transform, Pot, PotClay);
  drawPolygon(transform, ShadedClay, PotShade);
  drawPolygon(transform, Lip, PotLip);
  stroke(transform.pixel({-17, 2}), transform.pixel({17, 2}), 0, 0xfff29d80);
  stroke(transform.pixel({-8, 20}), transform.pixel({4, 20}), 0, 0xfff9a388);
}

void drawFace(const Transform& transform, State state, bool blinking, uint8_t outputLevel) {
  const float eyeShift = state == State::Listening ? 1 : 0;
  for (const float x : {-7.0f, 7.0f}) {
    disc(transform.pixel({x < 0 ? -12.0f : 12.0f, 13}), 1, 0xffffb095);
    if (blinking) {
      stroke(transform.pixel({x - 2, 10}), transform.pixel({x + 2, 10}), 0, Ink);
    } else {
      disc(transform.pixel({x + eyeShift, 10}), 2, Ink);
    }
  }
  if (state == State::Speaking) {
    const int opening = 1 + outputLevel / 72;
    disc(transform.pixel({0, 16}), opening, Ink);
  } else {
    stroke(transform.pixel({-2, 15}), transform.pixel({1, 16}), 0, Ink);
    stroke(transform.pixel({1, 16}), transform.pixel({3, 14}), 0, Ink);
  }
}

void drawListeningMarks(const Transform& transform) {
  stroke(transform.pixel({29, -18}), transform.pixel({32, -22}), 1, Cyan);
  stroke(transform.pixel({32, -13}), transform.pixel({37, -15}), 1, Cyan);
}

Pose poseFor(State state, int64_t nowUs, float outputLevel) {
  Pose pose;
  if (state == State::Idle || state == State::Connecting) return pose;

  const float sway = std::sin(Circle * static_cast<float>(nowUs % 2100000) / 2100000.0f);
  pose.y += sway;
  if (state == State::Listening) {
    pose.angle = 0.055f + sway * 0.035f;
    pose.leafAngle = 0.08f;
    pose.leafHeight = 1.05f;
  } else if (state == State::Speaking) {
    pose.y -= 2 + outputLevel;
    pose.angle = sway * 0.07f;
    pose.leafAngle = sway * 0.055f;
    pose.leafHeight = 1.0f - outputLevel * 0.13f;
  }
  return pose;
}

void animateMotion(Pose& pose, float progress) {
  if (motion == Motion::IdleSlide) {
    pose.x -= IdleSlideDistance * (0.5f - 0.5f * std::cos(Circle * progress));
    return;
  }
  const float lift = 4 * progress * (1 - progress);
  if (motion == Motion::Jump) {
    pose.y -= 11 * lift;
    pose.leafHeight *= 1.0f - 0.33f * lift;
    pose.angle += 0.10f * lift;
    return;
  }

  const float eased = progress * progress * (3 - 2 * progress);
  pose.angle += Circle * eased;
  pose.x += std::sin(Circle * progress) * 5;
  pose.y += (37 - pose.y) * lift;
  pose.leafHeight *= 1.0f - 0.30f * lift;
}

void releaseCanvas(lv_event_t*) {
  heap_caps_free(buffer);
  buffer = nullptr;
  canvas = nullptr;
}

}  // namespace

void init(lv_obj_t* parent, int x, int y) {
  if (canvas) return;
  constexpr auto format = LV_COLOR_FORMAT_ARGB8888;
  constexpr size_t bufferSize = LV_DRAW_BUF_SIZE(Width, Height, format);
  buffer = heap_caps_malloc(bufferSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!buffer) return;
  if (lv_draw_buf_init(&drawBuffer, Width, Height, format, LV_STRIDE_AUTO,
                      buffer, bufferSize) != LV_RESULT_OK) {
    releaseCanvas(nullptr);
    return;
  }
  std::memset(drawBuffer.data, 0, drawBuffer.header.stride * Height);
  canvas = lv_canvas_create(parent);
  lv_canvas_set_draw_buf(canvas, &drawBuffer);
  lv_obj_set_pos(canvas, x, y);
  lv_obj_set_clickable(canvas, false);
  lv_obj_set_scrollable(canvas, false);
  lv_obj_add_event_cb(canvas, releaseCanvas, LV_EVENT_DELETE, nullptr);
  nextFrameUs = 0;
  motionActive = false;
  idleFrameValid = false;
}

void update(State state, int64_t now_us, uint8_t output_level, bool idle_home) {
  if (!canvas || (now_us < nextFrameUs && lastState == state)) return;
  nextFrameUs = now_us + FrameUs;
  const auto idle_phase = now_us % BlinkPeriodUs;
  const bool blinking = state == State::Idle && idle_phase >= BlinkPeriodUs - BlinkClosedUs;
  const bool swaying = state == State::Idle && idle_home && !motionActive &&
                       idle_phase >= BlinkPeriodUs - IdleSwayUs;
  if (state == State::Idle && idleFrameValid && !motionActive && !swaying &&
      blinking == idleEyesClosed) return;
  lastState = state;

  const int64_t started = esp_timer_get_time();
  Pose pose = poseFor(state, now_us, output_level / 255.0f);
  if (swaying) {
    const auto phase = idle_phase - (BlinkPeriodUs - IdleSwayUs);
    const float wave = std::sin(Circle * static_cast<float>(phase) / IdleSwayUs);
    pose.leafAngle = 0.075f * wave;
    pose.leafHeight += 0.035f * wave;
  }
  if (motionActive) {
    const int64_t elapsed = now_us - motionStartUs;
    const int64_t duration = motion == Motion::Jump ? JumpUs : RollUs;
    motionActive = elapsed < duration;
    if (motionActive) {
      animateMotion(pose, static_cast<float>(std::max<int64_t>(0, elapsed)) / duration);
    }
  }
  const Transform transform{pose.x, pose.y, std::sin(pose.angle), std::cos(pose.angle)};
  std::memset(drawBuffer.data, 0, drawBuffer.header.stride * Height);
  const bool connecting = state == State::Connecting && !motionActive;
  const int shadowX = static_cast<int>(std::lround(pose.x));
  span(shadowX - 20, shadowX + 20, 64, 0xff142431);
  span(shadowX - 24, shadowX + 24, 65, 0xff142431);
  span(shadowX - 20, shadowX + 20, 66, 0xff142431);
  if (connecting) drawConnectingPulse(transform, now_us);
  drawLeaves(transform, pose);
  drawPot(transform);
  drawFace(transform, state, blinking, output_level);
  if (state == State::Listening && !motionActive) drawListeningMarks(transform);
  lv_obj_invalidate(canvas);
  idleFrameValid = state == State::Idle && !motionActive && !swaying;
  idleEyesClosed = blinking;
  const auto renderUs = static_cast<uint32_t>(esp_timer_get_time() - started);
  ++frames;
  connectingFrames += connecting;
  totalRenderUs += renderUs;
  maxRenderUs = std::max(maxRenderUs, renderUs);
}

void play(Motion requested, int64_t now_us) {
  if (!canvas) return;
  motion = requested;
  motionStartUs = now_us;
  motionActive = true;
  nextFrameUs = 0;
}

void stop_motion() {
  if (!motionActive) return;
  motionActive = false;
  nextFrameUs = 0;
}

void log_render_stats() {
  const auto bytes = buffer ? heap_caps_get_allocated_size(buffer) : 0;
  ESP_LOGI("Blink", "Blink render: canvas_psram=%u frames=%u connecting=%u "
                   "total_us=%llu max_us=%u",
           unsigned(bytes), unsigned(frames), unsigned(connectingFrames),
           static_cast<unsigned long long>(totalRenderUs), unsigned(maxRenderUs));
}

}  // namespace blink
