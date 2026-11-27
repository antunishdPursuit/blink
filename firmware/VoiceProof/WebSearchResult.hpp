#pragma once

#include "WebReaderText.hpp"
#include "cJSON.h"
#include <memory>

namespace web_search {
using web_reader::Text;

struct JsonDeleter {
  void operator()(cJSON *value) const { cJSON_Delete(value); }
};
using Json = std::unique_ptr<cJSON, JsonDeleter>;

inline const char *field(const cJSON *object, const char *key) {
  const auto *value = cJSON_GetObjectItemCaseSensitive(object, key);
  return cJSON_IsString(value) ? value->valuestring : "";
}

inline Text source_host(Text url) {
  constexpr Text scheme = "https://";
  if (!url.starts_with(scheme)) return {};
  url.remove_prefix(scheme.size());
  const Text host = url.substr(0, url.find_first_of("/?#"));
  if (host.empty() || host.find('.') == Text::npos ||
      !std::isalpha(static_cast<unsigned char>(host.back()))) return {};
  for (const unsigned char c : host)
    if (!std::isalnum(c) && c != '-' && c != '.') return {};
  return host;
}

inline bool select_result(const char *bytes, size_t length,
                          char *summary, size_t summary_size,
                          char *source, size_t source_size) {
  const Json json(cJSON_ParseWithLengthOpts(bytes, length, nullptr, true));
  if (!json || Text(field(json.get(), "status")) != "completed") return false;
  const auto *output = cJSON_GetObjectItemCaseSensitive(json.get(), "output");
  if (!cJSON_IsArray(output)) return false;
  const cJSON *item = nullptr;
  bool searched = false;
  cJSON_ArrayForEach(item, output) {
    if (Text(field(item, "type")) == "web_search_call" &&
        Text(field(item, "status")) == "completed") searched = true;
  }
  if (!searched) return false;

  cJSON_ArrayForEach(item, output) {
    if (Text(field(item, "type")) != "message" ||
        Text(field(item, "role")) != "assistant") continue;
    const auto *content = cJSON_GetObjectItemCaseSensitive(item, "content");
    if (!cJSON_IsArray(content)) continue;
    const cJSON *part = nullptr;
    cJSON_ArrayForEach(part, content) {
      if (Text(field(part, "type")) != "output_text") continue;
      const auto *annotations = cJSON_GetObjectItemCaseSensitive(part, "annotations");
      if (!cJSON_IsArray(annotations)) continue;
      const cJSON *annotation = nullptr;
      cJSON_ArrayForEach(annotation, annotations) {
        if (Text(field(annotation, "type")) != "url_citation") continue;
        const Text url = field(annotation, "url");
        if (url.size() >= source_size || source_host(url).empty() ||
            url.find_first_of(" \\\"<>") != Text::npos ||
            !std::all_of(url.begin(), url.end(), [](unsigned char c) {
              return c >= 0x21 && c <= 0x7e;
            })) continue;
        // The API places the cited Markdown link after the prose. Preserve
        // the exact URL from the annotation instead of rendering markup.
        const Text prose = field(part, "text");
        size_t end = std::min({prose.find(" (["), prose.find(" ["), prose.find("\n[")});
        // The result must fit on one card. Do not leave the first sentences
        // on screen with a source for a later, unrelated paragraph.
        const auto *start = cJSON_GetObjectItemCaseSensitive(annotation, "start_index");
        if (!cJSON_IsNumber(start) || start->valueint <= 0 ||
            start->valueint > 250) continue;
        size_t bytes_before_citation = 0;
        for (int chars = 0; chars < start->valueint && bytes_before_citation < prose.size();
             ++chars) {
          ++bytes_before_citation;
          while (bytes_before_citation < prose.size() &&
                 (static_cast<unsigned char>(prose[bytes_before_citation]) & 0xc0) == 0x80)
            ++bytes_before_citation;
        }
        end = std::min(end, bytes_before_citation);
        if (!web_reader::excerpt(prose.substr(0, end), summary, summary_size, true)) continue;
        std::memcpy(source, url.data(), url.size());
        source[url.size()] = '\0';
        return true;
      }
    }
  }
  return false;
}
}
