#pragma once

#include "esp_err.h"
#include <array>
#include <cstdint>

namespace update_host {
bool paired();
esp_err_t check();
bool can_install();
using AppHash = std::array<uint8_t, 32>;
enum class ReleaseState { Unknown, Unavailable, UpToDate, Ready, Building, Failed };
ReleaseState release(AppHash &hash);
esp_err_t install(const AppHash &expected);
void confirm_boot();
const char *submit(const char *note, bool &queued);
}
