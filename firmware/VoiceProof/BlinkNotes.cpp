#include "BlinkNotes.hpp"

#include "PhotoStorage.hpp"
#include "esp_timer.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace blink_notes {
namespace {

constexpr char FileName[] = "BLINKNOT.TXT";
constexpr char FileHeader[] = "Blink notes v1\n";
constexpr off_t HeaderBytes = sizeof(FileHeader) - 1;
constexpr size_t MaxNotes = 5;
constexpr size_t RecordBytes = MaxNoteBytes + 1;
constexpr off_t TailBytes = (MaxNotes + 2) * RecordBytes;
constexpr int64_t IoBudgetUs = 2000000;

struct File {
  int fd = -1;
  ~File() { if (fd >= 0) close(fd); }
};

struct Save {
  const char* note;
  size_t length;
  int64_t deadline;
};

struct Recall {
  char* output;
  size_t capacity;
  int64_t deadline;
};

bool expired(int64_t deadline) { return esp_timer_get_time() >= deadline; }

bool make_path(const char* root, char* path, size_t capacity) {
  const int length = std::snprintf(path, capacity, "%s/%s", root, FileName);
  return length > 0 && static_cast<size_t>(length) < capacity;
}

bool valid_note(const char* text, size_t length) {
  if (!length || length > MaxNoteBytes) return false;
  const auto* bytes = reinterpret_cast<const unsigned char*>(text);
  size_t index = 0;
  while (index < length) {
    const auto first = bytes[index++];
    if (first >= 0x20 && first <= 0x7E) continue;
    unsigned extra = 0;
    if (first >= 0xC2 && first <= 0xDF) extra = 1;
    else if (first >= 0xE0 && first <= 0xEF) extra = 2;
    else if (first >= 0xF0 && first <= 0xF4) extra = 3;
    else return false;

    if (length - index < extra) return false;
    const auto second = bytes[index];
    // Reject overlong encodings, surrogate halves and values above U+10FFFF.
    if ((first == 0xE0 && second < 0xA0) || (first == 0xED && second > 0x9F) ||
        (first == 0xF0 && second < 0x90) || (first == 0xF4 && second > 0x8F))
      return false;
    for (unsigned i = 0; i < extra; ++i)
      if ((bytes[index++] & 0xC0) != 0x80) return false;
  }
  return true;
}

esp_err_t inspect_file(int fd, int64_t deadline, off_t& end) {
  if (expired(deadline)) return ESP_ERR_TIMEOUT;
  struct stat info{};
  if (fstat(fd, &info) != 0) return ESP_FAIL;
  if (!S_ISREG(info.st_mode) || info.st_size < HeaderBytes)
    return ESP_ERR_INVALID_RESPONSE;
  if (expired(deadline)) return ESP_ERR_TIMEOUT;
  char header[HeaderBytes];
  if (pread(fd, header, sizeof(header), 0) != static_cast<ssize_t>(sizeof(header)))
    return ESP_FAIL;
  if (std::memcmp(header, FileHeader, sizeof(header)) != 0)
    return ESP_ERR_INVALID_RESPONSE;
  end = info.st_size;
  return expired(deadline) ? ESP_ERR_TIMEOUT : ESP_OK;
}

esp_err_t recover_tail(int fd, int64_t deadline, off_t& end) {
  if (end == HeaderBytes) return ESP_OK;
  const off_t start = std::max(HeaderBytes - 1,
                               end - static_cast<off_t>(RecordBytes + 1));
  const size_t length = static_cast<size_t>(end - start);
  char tail[RecordBytes + 1];
  if (pread(fd, tail, length, start) != static_cast<ssize_t>(length))
    return ESP_FAIL;
  if (expired(deadline)) return ESP_ERR_TIMEOUT;

  // A power loss can cut a write short. Preserve committed notes and remove
  // only an unfinished suffix small enough to have come from this app.
  size_t next = length;
  while (next && tail[next - 1] != '\n') --next;
  if (!next || length - next > MaxNoteBytes) return ESP_ERR_INVALID_RESPONSE;
  if (next != length) {
    end = start + next;
    if (ftruncate(fd, end) != 0) return ESP_FAIL;
  }
  return ESP_OK;
}

esp_err_t save_to_card(const char* root, void* context) {
  const auto& operation = *static_cast<const Save*>(context);
  if (expired(operation.deadline)) return ESP_ERR_TIMEOUT;
  char path[96];
  if (!make_path(root, path, sizeof(path))) return ESP_ERR_INVALID_SIZE;

  File file;
  file.fd = open(path, O_RDWR);
  off_t end = 0;
  char record[HeaderBytes + RecordBytes];
  size_t size = 0;
  if (file.fd < 0 && errno == ENOENT) {
    if (expired(operation.deadline)) return ESP_ERR_TIMEOUT;
    // Never create over an existing file, even if another task or card
    // reader just made one with the same name.
    file.fd = open(path, O_RDWR | O_CREAT | O_EXCL, S_IRUSR | S_IWUSR);
    if (file.fd < 0) return ESP_FAIL;
    std::memcpy(record, FileHeader, HeaderBytes);
    size = HeaderBytes;
  } else if (file.fd < 0) {
    return ESP_FAIL;
  } else {
    const auto inspected = inspect_file(file.fd, operation.deadline, end);
    if (inspected != ESP_OK) return inspected;
    const auto recovered = recover_tail(file.fd, operation.deadline, end);
    if (recovered != ESP_OK) return recovered;
  }

  std::memcpy(record + size, operation.note, operation.length);
  size += operation.length;
  record[size++] = '\n';
  if (end && lseek(file.fd, end, SEEK_SET) != end) return ESP_FAIL;
  if (expired(operation.deadline)) {
    if (!end) {
      close(file.fd);
      file.fd = -1;
      unlink(path);
    }
    return ESP_ERR_TIMEOUT;
  }
  const auto written = write(file.fd, record, size);
  if (written != static_cast<ssize_t>(size)) {
    if (!end) {
      close(file.fd);
      file.fd = -1;
      unlink(path);
    } else if (written > 0) {
      ftruncate(file.fd, end);
    }
    return ESP_FAIL;
  }
  return fsync(file.fd) == 0 ? ESP_OK : ESP_FAIL;
}

esp_err_t recall_from_card(const char* root, void* context) {
  const auto& operation = *static_cast<const Recall*>(context);
  if (expired(operation.deadline)) return ESP_ERR_TIMEOUT;
  char path[96];
  if (!make_path(root, path, sizeof(path))) return ESP_ERR_INVALID_SIZE;

  File file;
  file.fd = open(path, O_RDONLY);
  if (file.fd < 0) return errno == ENOENT ? ESP_ERR_NOT_FINISHED : ESP_FAIL;
  off_t end = 0;
  const auto inspected = inspect_file(file.fd, operation.deadline, end);
  if (inspected != ESP_OK) return inspected;
  if (end == HeaderBytes) return ESP_ERR_NOT_FINISHED;

  // Newest five records, a possibly incomplete final line, and at most
  // one partially represented older record. No full-file scans are needed.
  const off_t start = std::max(HeaderBytes, end - TailBytes);
  const size_t length = static_cast<size_t>(end - start);
  char tail[TailBytes];
  if (pread(file.fd, tail, length, start) != static_cast<ssize_t>(length))
    return ESP_FAIL;
  if (expired(operation.deadline)) return ESP_ERR_TIMEOUT;
  size_t cursor = length;
  while (cursor && tail[cursor - 1] != '\n') --cursor;
  if (length - cursor > MaxNoteBytes) return ESP_ERR_INVALID_RESPONSE;

  size_t used = 0;
  for (size_t number = 1; cursor && number <= MaxNotes; ++number) {
    const size_t last = cursor - 1;
    size_t first = last;
    while (first && tail[first - 1] != '\n') --first;
    if (!first && start != HeaderBytes) break;
    const size_t note_length = last - first;
    if (!valid_note(tail + first, note_length)) return ESP_ERR_INVALID_RESPONSE;
    if (used + 3 + note_length + 2 > operation.capacity) {
      if (!used) return ESP_ERR_INVALID_SIZE;
      break;
    }
    operation.output[used++] = static_cast<char>('0' + number);
    operation.output[used++] = '.';
    operation.output[used++] = ' ';
    std::memcpy(operation.output + used, tail + first, note_length);
    used += note_length;
    operation.output[used++] = '\n';
    operation.output[used] = '\0';
    cursor = first;
  }
  return used ? ESP_OK : ESP_ERR_NOT_FINISHED;
}

}  // namespace

esp_err_t save(const char* note) {
  if (!note) return ESP_ERR_INVALID_ARG;
  size_t length = strnlen(note, MaxNoteBytes + 1);
  if (length > MaxNoteBytes) return ESP_ERR_INVALID_ARG;
  while (length && *note == ' ') {
    ++note;
    --length;
  }
  while (length && note[length - 1] == ' ') --length;
  if (!valid_note(note, length)) return ESP_ERR_INVALID_ARG;
  Save operation{note, length, esp_timer_get_time() + IoBudgetUs};
  return photo_storage::with_card(save_to_card, &operation);
}

esp_err_t recall(char* output, size_t capacity) {
  if (!output || !capacity) return ESP_ERR_INVALID_ARG;
  output[0] = '\0';
  Recall operation{output, capacity, esp_timer_get_time() + IoBudgetUs};
  const auto result = photo_storage::with_card(recall_from_card, &operation);
  if (result != ESP_OK) output[0] = '\0';
  return result;
}

}  // namespace blink_notes
