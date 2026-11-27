#pragma once
#include "esp_err.h"

namespace web_reader {
struct Result {
  char summary[241]{};
  char source[385]{};
  const char *kind = nullptr;
};

using Cancelled = bool (*)(void *);
esp_err_t read(Result &result, Cancelled cancelled, void *context);
}
