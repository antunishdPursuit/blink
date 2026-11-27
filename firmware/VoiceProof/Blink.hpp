#pragma once

#include <cstdint>
#include "lvgl.h"

namespace blink {

inline constexpr int Width = 92;
inline constexpr int Height = 74;

enum class State { Idle, Connecting, Listening, Speaking };
enum class Motion { Roll, Jump, IdleSlide };

// Call from the LVGL UI context.
void init(lv_obj_t* parent, int x, int y);
void update(State state, int64_t now_us, uint8_t output_level, bool idle_home);
void play(Motion motion, int64_t now_us);
void stop_motion();
void log_render_stats();

}  // namespace blink
