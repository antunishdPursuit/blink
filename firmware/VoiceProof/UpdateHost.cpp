#include "UpdateHost.hpp"

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_ota_ops.h"
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_log.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#if __has_include("blink_update_host_private.h")
#include "blink_update_host_private.h"

namespace {
struct Response {
  char data[384]{};
  size_t used = 0;
  bool too_large = false;
};

esp_err_t read_response(esp_http_client_event_t *event) {
  if (event->event_id != HTTP_EVENT_ON_DATA) return ESP_OK;
  auto &response = *static_cast<Response *>(event->user_data);
  const size_t length = event->data_len;
  if (length >= sizeof(response.data) - response.used) {
    response.too_large = true;
  } else if (!response.too_large) {
    std::memcpy(response.data + response.used, event->data, length);
    response.used += length;
  }
  return ESP_OK;
}

bool make_url(const char *path, char *url, size_t capacity) {
  constexpr size_t suffix = sizeof("/status") - 1;
  constexpr size_t length = sizeof(BLINK_HOST_STATUS_URL) - 1;
  static_assert(length > suffix);
  if (std::strcmp(BLINK_HOST_STATUS_URL + length - suffix, "/status") ||
      std::strncmp(BLINK_HOST_STATUS_URL, "https://", 8)) return false;
  const int written = std::snprintf(url, capacity, "%.*s%s", int(length - suffix),
                                    BLINK_HOST_STATUS_URL, path);
  return written > 0 && static_cast<size_t>(written) < capacity;
}

esp_http_client_config_t client_config(const char *url) {
  esp_http_client_config_t config{};
  config.url = url;
#if defined(BLINK_HOST_PUBLIC_CA)
  config.crt_bundle_attach = esp_crt_bundle_attach;
#else
  config.cert_pem = BLINK_HOST_CERT;
#endif
  config.disable_auto_redirect = true;
  return config;
}

esp_err_t authorize(esp_http_client_handle_t client) {
  return esp_http_client_set_header(client, "Authorization", BLINK_HOST_AUTH);
}

int request(const char *path, Response &response, const char *name = nullptr,
            const char *value = nullptr) {
  char url[sizeof(BLINK_HOST_STATUS_URL) + 16];
  if (!make_url(path, url, sizeof(url))) return 0;

  auto *json = name ? cJSON_CreateObject() : nullptr;
  char *body = json && cJSON_AddStringToObject(json, name, value)
                   ? cJSON_PrintUnformatted(json) : nullptr;
  cJSON_Delete(json);
  if (name && !body) return 0;

  auto config = client_config(url);
  config.timeout_ms = name ? 18000 : 2500;
  config.method = name ? HTTP_METHOD_POST : HTTP_METHOD_GET;
  config.event_handler = read_response;
  config.user_data = &response;
  const auto client = esp_http_client_init(&config);
  int code = 0;
  if (client) {
    auto result = authorize(client);
    if (result == ESP_OK && body)
      result = esp_http_client_set_header(client, "Content-Type", "application/json");
    if (result == ESP_OK && body)
      result = esp_http_client_set_post_field(client, body, std::strlen(body));
    if (result == ESP_OK && esp_http_client_perform(client) == ESP_OK && !response.too_large)
      code = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
  }
  cJSON_free(body);
  return code;
}
}
#endif

namespace update_host {
bool paired() {
#if __has_include("blink_update_host_private.h")
  return true;
#else
  return false;
#endif
}

esp_err_t check() {
#if __has_include("blink_update_host_private.h")
  Response response{};
  return request("/status", response) == 200 ? ESP_OK : ESP_FAIL;
#else
  return ESP_ERR_NOT_SUPPORTED;
#endif
}

bool can_install() {
#if defined(CONFIG_SECURE_SIGNED_ON_UPDATE) && defined(CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE)
  return paired() && esp_ota_get_next_update_partition(nullptr);
#else
  return false;
#endif
}

ReleaseState release(AppHash &hash) {
#if __has_include("blink_update_host_private.h")
  if (!can_install()) return ReleaseState::Unavailable;
  Response response{};
  const int code = request("/release", response);
  if (code == 404) return ReleaseState::UpToDate;
  if (code == 202) return ReleaseState::Building;
  if (code == 422) return ReleaseState::Failed;
  if (code != 200) return ReleaseState::Unavailable;
  auto *json = cJSON_ParseWithOpts(response.data, nullptr, true);
  const auto *value = cJSON_GetObjectItemCaseSensitive(json, "app_elf_sha256");
  const char *hex = cJSON_IsString(value) ? value->valuestring : "";
  constexpr char digits[] = "0123456789abcdef";
  const size_t hex_length = hash.size() * 2;
  const bool valid = std::strlen(hex) == hex_length && std::strspn(hex, digits) == hex_length;
  if (valid) {
    for (size_t i = 0; i < hash.size(); ++i) {
      const auto hi = std::strchr(digits, hex[2 * i]) - digits;
      const auto lo = std::strchr(digits, hex[2 * i + 1]) - digits;
      hash[i] = static_cast<uint8_t>(hi * 16 + lo);
    }
  }
  cJSON_Delete(json);
  if (!valid) return ReleaseState::Unavailable;
  return std::memcmp(hash.data(), esp_app_get_description()->app_elf_sha256, hash.size())
      ? ReleaseState::Ready : ReleaseState::UpToDate;
#else
  (void)hash;
  return ReleaseState::Unavailable;
#endif
}

esp_err_t install(const AppHash &expected) {
#if __has_include("blink_update_host_private.h") && defined(CONFIG_SECURE_SIGNED_ON_UPDATE) && \
    defined(CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE)
  if (!can_install()) return ESP_ERR_NOT_SUPPORTED;
  char url[sizeof(BLINK_HOST_STATUS_URL) + 16];
  if (!make_url("/firmware", url, sizeof(url))) return ESP_ERR_INVALID_ARG;
  auto config = client_config(url);
  config.timeout_ms = 10000;
  config.buffer_size = 4096;
  const auto client = esp_http_client_init(&config);
  if (!client) return ESP_ERR_NO_MEM;

  auto result = authorize(client);
  if (result == ESP_OK) result = esp_http_client_open(client, 0);
  if (result == ESP_OK) {
    const auto size = esp_http_client_fetch_headers(client);
    const auto *target = esp_ota_get_next_update_partition(nullptr);
    if (esp_http_client_get_status_code(client) != 200) {
      result = ESP_ERR_NOT_FOUND;
    } else if (!target || size <= 0 || size > target->size) {
      result = ESP_ERR_INVALID_SIZE;
    } else {
      auto *buffer = static_cast<char *>(std::malloc(4096));
      if (!buffer) {
        result = ESP_ERR_NO_MEM;
      } else {
        // Read the complete image header and descriptor before erasing a slot.
        constexpr size_t descriptor_offset = sizeof(esp_image_header_t) +
                                            sizeof(esp_image_segment_header_t);
        constexpr size_t header_size = descriptor_offset + sizeof(esp_app_desc_t);
        const int header_read = esp_http_client_read_response(client, buffer, header_size);
        esp_app_desc_t incoming{};
        if (header_read == header_size) {
          std::memcpy(&incoming, buffer + descriptor_offset, sizeof(incoming));
        }
        const auto *running = esp_app_get_description();
        if (header_read != header_size || incoming.magic_word != ESP_APP_DESC_MAGIC_WORD ||
            std::strncmp(incoming.project_name, running->project_name, sizeof(incoming.project_name)) ||
            !std::memcmp(incoming.app_elf_sha256, running->app_elf_sha256, sizeof(incoming.app_elf_sha256)) ||
            std::memcmp(incoming.app_elf_sha256, expected.data(), expected.size())) {
          result = ESP_ERR_INVALID_VERSION;
        } else {
          esp_ota_handle_t handle{};
          result = esp_ota_begin(target, OTA_WITH_SEQUENTIAL_WRITES, &handle);
          if (result == ESP_OK) {
            result = esp_ota_write(handle, buffer, header_size);
            int64_t remaining = size - header_size;
            while (result == ESP_OK && remaining > 0) {
              const int amount = esp_http_client_read(client, buffer, remaining < 4096 ? remaining : 4096);
              if (amount <= 0) {
                result = ESP_ERR_INVALID_SIZE;
                break;
              }
              result = esp_ota_write(handle, buffer, amount);
              remaining -= amount;
            }
            if (result == ESP_OK && !esp_http_client_is_complete_data_received(client))
              result = ESP_ERR_INVALID_SIZE;
            if (result == ESP_OK) {
              result = esp_ota_end(handle);
              if (result == ESP_OK) result = esp_ota_set_boot_partition(target);
            } else {
              esp_ota_abort(handle);
            }
          }
        }
        std::free(buffer);
      }
    }
  }
  esp_http_client_cleanup(client);
  return result;
#else
  (void)expected;
  return ESP_ERR_NOT_SUPPORTED;
#endif
}

void confirm_boot() {
#if defined(CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE)
  esp_ota_img_states_t state{};
  const auto *running = esp_ota_get_running_partition();
  if (esp_ota_get_state_partition(running, &state) == ESP_OK &&
      state == ESP_OTA_IMG_PENDING_VERIFY) {
    const auto status = esp_ota_mark_app_valid_cancel_rollback();
    ESP_LOGI("BlinkUpdate", "OTA boot check on %s: %s", running->label, esp_err_to_name(status));
    if (status != ESP_OK) esp_ota_mark_app_invalid_rollback_and_reboot();
  }
#endif
}

const char *submit(const char *requested_note, bool &accepted) {
  accepted = false;
#if __has_include("blink_update_host_private.h")
  Response draft{};
  const auto status = request("/draft", draft, "request", requested_note);
  if (status == 422) return "The Mac declined this draft.";
  if (status == 409) return "The host has a pending or recent request. Check the Codex thread.";
  if (status != 201) return "Update host unavailable. Request not sent.";

  auto *json = cJSON_ParseWithOpts(draft.data, nullptr, true);
  const auto *id = cJSON_GetObjectItemCaseSensitive(json, "draft_id");
  const auto *note = cJSON_GetObjectItemCaseSensitive(json, "draft");
  int queued = 0;
  if (cJSON_IsString(id) && std::strlen(id->valuestring) == 24 &&
      cJSON_IsString(note) && !std::strcmp(note->valuestring, requested_note)) {
    Response approval{};
    queued = request("/approve", approval, "draft_id", id->valuestring);
  }
  cJSON_Delete(json);
  accepted = queued == 202;
  return accepted ? "Queued in the Blink Codex thread."
                       : "Delivery unconfirmed. Check the Codex thread before retrying.";
#else
  (void)requested_note;
  return "Update host not paired.";
#endif
}
}
