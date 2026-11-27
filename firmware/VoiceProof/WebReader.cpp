#include "WebReader.hpp"
#include "WebReaderText.hpp"

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cstdio>
#include <cstdlib>
#include <memory>

#if __has_include("blink_web_reader_private.h")
#include "blink_web_reader_private.h"
#endif

namespace web_reader {
namespace {
#ifdef BLINK_WEB_READER_ORIGIN
constexpr char Origin[] = BLINK_WEB_READER_ORIGIN;
#else
constexpr char Origin[] = "";
#endif
constexpr char Tag[] = "WebReader";
constexpr size_t PrefixCapacity = 8 * 1024;
constexpr size_t DiscardLimit = 24 * 1024;
constexpr int64_t BudgetUs = 12000000;

enum class Kind { Robots, Agent, Index, Page };

struct Headers {
  bool plain = false, markdown = false, html = false, encoded = false, close = false;
};

esp_err_t header_event(esp_http_client_event_t *event) {
  if (event->event_id != HTTP_EVENT_ON_HEADER) return ESP_OK;
  auto &headers = *static_cast<Headers *>(event->user_data);
  const Text name = event->header_key, value = event->header_value;
  if (equals_ci(name, "Content-Type")) {
    const Text type = trim(value.substr(0, value.find(';')));
    headers.plain = equals_ci(type, "text/plain");
    headers.markdown = equals_ci(type, "text/markdown");
    headers.html = equals_ci(type, "text/html");
  } else if (equals_ci(name, "Content-Encoding")) {
    headers.encoded |= !equals_ci(trim(value), "identity");
  } else if (equals_ci(name, "Connection")) {
    headers.close |= equals_ci(trim(value), "close");
  }
  return ESP_OK;
}

struct HttpCleanup {
  void operator()(esp_http_client_handle_t client) const {
    if (client) esp_http_client_cleanup(client);
  }
};

struct Lookup {
  char *const buffer;
  const Cancelled cancelled;
  void *const context;
  const int64_t deadline;
  Headers headers{};
  std::unique_ptr<esp_http_client, HttpCleanup> client;
  bool reuse = false;
  size_t length = 0;

  bool expired() const { return cancelled(context) || esp_timer_get_time() >= deadline; }

  esp_err_t init() {
    esp_http_client_config_t config{};
    config.url = Origin;
    config.user_agent = "Blink/1.0";
    config.crt_bundle_attach = esp_crt_bundle_attach;
    config.disable_auto_redirect = true;
    config.timeout_ms = 1800;
    config.buffer_size = 1024;
    config.buffer_size_tx = 512;
    config.event_handler = header_event;
    config.user_data = &headers;
    client.reset(esp_http_client_init(&config));
    if (!client) return ESP_ERR_NO_MEM;
    return esp_http_client_set_header(client.get(), "Accept-Encoding", "identity");
  }

  void discard(int64_t content_length) {
    const auto handle = client.get();
    if (!headers.close && content_length <= static_cast<int64_t>(DiscardLimit)) {
      // Drain error pages without holding or parsing them. A fully consumed
      // response lets the next request reuse the same TLS connection.
      for (size_t consumed = 0; !expired() && consumed < DiscardLimit;) {
        const int bytes = esp_http_client_read(handle, buffer, 1024);
        if (bytes < 0) break;
        if (esp_http_client_is_complete_data_received(handle)) {
          reuse = true;
          return;
        }
        if (!bytes) break;
        consumed += static_cast<size_t>(bytes);
      }
    }
    esp_http_client_close(handle);
    // Cleanup also removes unread response bytes buffered inside the client.
    client.reset();
  }

  esp_err_t fetch(const char *path, Kind kind, Result &result) {
    length = 0;
    if (expired()) return ESP_ERR_TIMEOUT;
    char url[sizeof(result.source)];
    std::snprintf(url, sizeof(url), "%s%s", Origin, path);
    auto status = client ? ESP_OK : init();
    if (status != ESP_OK) return status;
    int64_t content_length;
    int http;
    for (unsigned attempt = 0;; ++attempt) {
      const auto handle = client.get();
      headers = {};
      status = esp_http_client_set_url(handle, url);
      if (status != ESP_OK) return status;
      status = esp_http_client_open(handle, 0);
      content_length = status == ESP_OK ? esp_http_client_fetch_headers(handle) : -1;
      http = status == ESP_OK ? esp_http_client_get_status_code(handle) : -1;
      if (http > 0) break;
      if (!reuse || attempt || expired())
        return status == ESP_OK ? ESP_ERR_INVALID_RESPONSE : status;
      // The server can close a persistent connection between requests.
      status = init();
      if (status != ESP_OK) return status;
    }
    reuse = false;
    const auto handle = client.get();
    ESP_LOGI(Tag, "%s status=%d", path, http);
    if (expired()) return ESP_ERR_TIMEOUT;
    if (http == 404 || http == 410) {
      discard(content_length);
      return ESP_ERR_NOT_FOUND;
    }
    if (http != 200 || headers.encoded ||
        (content_length < 0 && !esp_http_client_is_chunked_response(handle)))
      return ESP_ERR_INVALID_RESPONSE;
    if (kind == Kind::Robots && !headers.plain) return ESP_ERR_INVALID_RESPONSE;
    if ((kind == Kind::Agent || kind == Kind::Index) && !headers.plain && !headers.markdown) {
      discard(content_length);
      return ESP_ERR_NOT_FOUND;
    }
    if (kind == Kind::Page && !headers.html) return ESP_ERR_INVALID_RESPONSE;

    while (!expired() && length < PrefixCapacity) {
      const auto amount = std::min<size_t>(1024, PrefixCapacity - length);
      const int bytes = esp_http_client_read(handle, buffer + length, static_cast<int>(amount));
      if (bytes < 0) return ESP_FAIL;
      if (bytes == 0 && !esp_http_client_is_complete_data_received(handle))
        return ESP_ERR_INVALID_RESPONSE;
      length += static_cast<size_t>(bytes);
      const Text text(buffer, length);
      const bool complete = esp_http_client_is_complete_data_received(handle);
      if (kind == Kind::Robots) {
        if (complete) {
          reuse = !headers.close;
          if (!reuse) client.reset();
          return ESP_OK;
        }
      } else {
        // For an agent file, only use complete lines unless the body ended.
        const size_t last_line = text.rfind('\n');
        const Text prefix = complete || kind == Kind::Page
                                ? text : text.substr(0, last_line == Text::npos ? 0 : last_line + 1);
        const Text snippet = kind == Kind::Page ? meta_description(prefix)
                                                : agent_intro(prefix, kind == Kind::Index);
        if (excerpt(snippet, result.summary, sizeof(result.summary), kind != Kind::Page)) {
          std::snprintf(result.source, sizeof(result.source), "%s", url);
          result.kind = kind == Kind::Agent ? "Agent page" :
                        kind == Kind::Index ? "llms.txt" : "Page summary";
          ESP_LOGI(Tag, "%s source=%s bytes=%u", result.kind, path, unsigned(length));
          return expired() ? ESP_ERR_TIMEOUT : ESP_OK;
        }
        if (complete) {
          reuse = !headers.close;
          if (!reuse) client.reset();
          return ESP_ERR_NOT_FOUND;
        }
      }
      if (!bytes) break;
    }
    if (expired()) return ESP_ERR_TIMEOUT;
    client.reset();
    return kind == Kind::Robots ? ESP_ERR_INVALID_SIZE : ESP_ERR_NOT_FOUND;
  }
};
}

esp_err_t read(Result &result, Cancelled cancelled, void *context) {
  result = {};
  if (!*Origin) return ESP_ERR_NOT_SUPPORTED;
  const int64_t began = esp_timer_get_time();
  constexpr auto internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  const auto free_before = heap_caps_get_free_size(internal);
  const auto largest_before = heap_caps_get_largest_free_block(internal);
  std::unique_ptr<char, decltype(&free)> buffer(
      static_cast<char *>(heap_caps_malloc(PrefixCapacity, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)), free);
  if (!buffer) return ESP_ERR_NO_MEM;
  Lookup lookup{buffer.get(), cancelled, context, began + BudgetUs};
  const char *const paths[]{"/agent", "/llms.txt", "/"};
  constexpr Kind kinds[]{Kind::Agent, Kind::Index, Kind::Page};

  // The robots body and the source prefix share a buffer. Resolve the policy
  // for every fixed candidate before the next HTTP response can replace it.
  auto status = lookup.fetch("/robots.txt", Kind::Robots, result);
  if (status == ESP_OK || status == ESP_ERR_NOT_FOUND) {
    const Text rules(buffer.get(), status == ESP_OK ? lookup.length : 0);
    bool allowed[3]{};
    for (size_t i = 0; i < 3; ++i) allowed[i] = robots_allows(rules, paths[i]);
    status = ESP_ERR_NOT_FOUND;
    for (size_t i = 0; i < 3; ++i) {
      if (!allowed[i]) continue;
      status = lookup.fetch(paths[i], kinds[i], result);
      if (status != ESP_ERR_NOT_FOUND) break;
    }
  }
  lookup.client.reset();
  ESP_LOGI(Tag, "result=%s ms=%u internal=%u->%u min=%u largest=%u->%u worker_stack=%u",
           esp_err_to_name(status), unsigned((esp_timer_get_time() - began) / 1000),
           unsigned(free_before), unsigned(heap_caps_get_free_size(internal)),
           unsigned(heap_caps_get_minimum_free_size(internal)), unsigned(largest_before),
           unsigned(heap_caps_get_largest_free_block(internal)),
           unsigned(uxTaskGetStackHighWaterMark(nullptr)));
  return status;
}
}
