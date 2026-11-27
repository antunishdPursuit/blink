#pragma once
#include "esp_err.h"

namespace voice_memo {
enum class State { Idle, Recording, Playing, Exporting, Error };
State state();
bool busy();
unsigned seconds();
bool has_clip();
esp_err_t record();
esp_err_t play();
void stop();
esp_err_t export_usb();
}
