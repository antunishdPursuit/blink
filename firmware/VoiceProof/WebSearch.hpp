#pragma once

#include "WebReader.hpp"

namespace web_search {
esp_err_t search(const char *query, const char *api_key, const char *model,
                 web_reader::Result &result, web_reader::Cancelled cancelled,
                 void *context);
}
