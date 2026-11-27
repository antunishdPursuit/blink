#pragma once

namespace touchless_input {
// Run once after board audio initialization, before starting UI or sensor tasks.
void init_port_a_power();

enum class Gesture {
  None, Left, Right, Up, Down, Forward, Backward,
  Clockwise, Counterclockwise, Wave, Mixed,
};
enum class GestureStatus { Starting, Ready, Unavailable };

struct Input {
  int swipe = 0;  // Left is -1, right is +1.
  bool near = false;
  Gesture gesture = Gesture::None;
  GestureStatus gesture_status = GestureStatus::Starting;
  unsigned gesture_count = 0;
};

// Call only from the UI thread. I2C transactions run in the sensor task.
void set_active(bool active, bool diagnostics = false);
// Consume the pending event and return the current readiness.
Input read();
const char* gesture_name(Gesture gesture);
}
