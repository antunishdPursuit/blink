#pragma once
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstring>
#include <string_view>

namespace web_reader {
using Text = std::string_view;

inline bool whitespace(char c) { return c == ' ' || c == '\r' || c == '\n' || c == '\t'; }
inline Text trim(Text text) {
  while (!text.empty() && whitespace(text.front())) text.remove_prefix(1);
  while (!text.empty() && whitespace(text.back())) text.remove_suffix(1);
  return text;
}

inline bool equals_ci(Text left, Text right) {
  return left.size() == right.size() &&
         std::equal(left.begin(), left.end(), right.begin(), [](char a, char b) {
           return std::tolower(static_cast<unsigned char>(a)) ==
                  std::tolower(static_cast<unsigned char>(b));
         });
}

inline Text line(Text &text) {
  const auto end = text.find('\n');
  const Text first = text.substr(0, end);
  text.remove_prefix(end == Text::npos ? text.size() : end + 1);
  return trim(first);
}

inline bool pattern_matches(Text pattern, Text path) {
  const bool full = pattern.ends_with('$');
  if (full) pattern.remove_suffix(1);
  size_t index = 0, byte = 0, wildcard = Text::npos, resume = 0;
  while (byte < path.size()) {
    if (index == pattern.size() && !full) return true;
    if (index < pattern.size() && pattern[index] == '*') {
      wildcard = index++;
      resume = byte;
    } else if (index < pattern.size() && pattern[index] == path[byte]) {
      ++index;
      ++byte;
    } else if (wildcard != Text::npos) {
      index = wildcard + 1;
      byte = ++resume;
    } else {
      return false;
    }
  }
  return std::all_of(pattern.begin() + index, pattern.end(), [](char c) { return c == '*'; });
}

inline bool robots_allows(Text text, Text path) {
  if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
  struct Match { size_t length = 0; bool allowed = true; };
  Match general, blink;
  bool specific_seen = false, in_rules = false, general_agent = false, blink_agent = false;
  while (!text.empty()) {
    Text row = line(text);
    row = trim(row.substr(0, row.find('#')));
    if (row.empty()) continue;
    const auto colon = row.find(':');
    if (colon == Text::npos) continue;
    const Text key = trim(row.substr(0, colon)), value = trim(row.substr(colon + 1));
    if (equals_ci(key, "user-agent")) {
      if (in_rules) general_agent = blink_agent = in_rules = false;
      general_agent |= value == "*";
      blink_agent |= equals_ci(value, "Blink");
      specific_seen |= blink_agent;
      continue;
    }
    const bool allow = equals_ci(key, "allow");
    if (!allow && !equals_ci(key, "disallow")) continue;
    in_rules = true;
    if ((!general_agent && !blink_agent) || value.empty()) continue;
    // A fixed ASCII target can be matched without URL decoding. Treat encoded
    // or non-ASCII patterns conservatively to avoid bypassing a restriction.
    for (const unsigned char c : value)
      if (c == '%' || c <= 0x20 || c >= 0x7f) return false;
    if (!value.starts_with('/') || !pattern_matches(value, path)) continue;
    auto update = [&](Match &match) {
      if (value.size() > match.length || (value.size() == match.length && allow))
        match = {value.size(), allow};
    };
    if (general_agent) update(general);
    if (blink_agent) update(blink);
  }
  return (specific_seen ? blink : general).allowed;
}

// Copy a printable excerpt for a pixel-only label. The conversation receives
// a fixed status message, never the excerpt. Stop at three sentence endings.
inline bool excerpt(Text input, char *output, size_t capacity, bool markdown) {
  size_t length = 0;
  unsigned sentences = 0;
  bool space = false;
  if (capacity < 5) return false;
  output[0] = '\0';
  while (!input.empty() && length + 4 < capacity) {
    unsigned char c = input.front();
    input.remove_prefix(1);
    if (c == '&') {
      struct Entity { Text name; char value; };
      constexpr Entity entities[]{{"amp;", '&'}, {"apos;", '\''}, {"quot;", '"'},
                                  {"lt;", '<'}, {"gt;", '>'}, {"#39;", '\''}, {"nbsp;", ' '}};
      for (const auto &entity : entities) {
        if (input.starts_with(entity.name)) {
          input.remove_prefix(entity.name.size());
          c = entity.value;
          break;
        }
      }
      if (c == '&' && input.starts_with('#')) {
        Text digits = input.substr(1);
        const bool hex = digits.starts_with('x') || digits.starts_with('X');
        if (hex) digits.remove_prefix(1);
        const size_t end = digits.find(';');
        if (end > 0 && end < 7) {
          unsigned codepoint = 0;
          const auto parsed = std::from_chars(digits.data(), digits.data() + end,
                                              codepoint, hex ? 16 : 10);
          if (parsed.ec == std::errc{} && parsed.ptr == digits.data() + end) {
            input.remove_prefix(end + 2 + hex);
            c = codepoint < 128 ? static_cast<unsigned char>(codepoint) : '?';
          }
        }
      }
    }
    if (c == 0xe2 && input.size() >= 2 && static_cast<unsigned char>(input[0]) == 0x80) {
      const auto punctuation = static_cast<unsigned char>(input[1]);
      if (punctuation == 0x98 || punctuation == 0x99) c = 39;
      else if (punctuation == 0x9c || punctuation == 0x9d) c = '"';
      else if (punctuation == 0x93 || punctuation == 0x94) c = '-';
      if (c != 0xe2) input.remove_prefix(2);
    }
    if (whitespace(c)) {
      space = length != 0;
      continue;
    }
    if (markdown && (c == '*' || c == '`' || c == '#' || c == '>')) continue;
    // Strip control codes and replace unsupported multi-byte glyphs for the
    // board font. Continuation bytes never become stray glyphs.
    if (c < 32 || c == 127 || (c & 0xc0) == 0x80) continue;
    if (c >= 128) c = '?';
    if (space) output[length++] = ' ';
    space = false;
    output[length++] = static_cast<char>(c);
    if ((c == '.' || c == '!' || c == '?') &&
        (input.empty() || whitespace(input.front())) && ++sentences == 3) {
      output[length] = '\0';
      return true;
    }
  }
  if (!input.empty()) {
    // Avoid ending the visible excerpt with a half word.
    size_t end = length;
    while (end && output[end - 1] != ' ') --end;
    if (end) length = end - 1;
    std::memcpy(output + length, "...", 3);
    length += 3;
  }
  output[length] = '\0';
  return length != 0;
}

inline Text agent_intro(Text text, bool index) {
  if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
  text = trim(text);
  if (text.empty() || text.front() == '<') return {};
  if (index && !text.starts_with("# ")) return {};
  while (!text.empty()) {
    Text paragraph = line(text);
    if (paragraph.starts_with("##")) return {};
    if (paragraph.starts_with('#') || paragraph.empty() || paragraph.starts_with('[') ||
        paragraph.starts_with("- ") || paragraph.starts_with("* ")) continue;
    if (paragraph.starts_with('>')) paragraph = trim(paragraph.substr(1));
    // An introduction is plain prose. Never interpret link markup or fences.
    if (paragraph.empty() || paragraph.find_first_of("[<`") != Text::npos) continue;
    return paragraph;
  }
  return {};
}

inline Text meta_description(Text html) {
  // Examine real tags in the head. Skip comments and entire raw-text
  // elements. A script string or commented-out tag cannot become a summary.
  while (!html.empty()) {
    const size_t start = html.find('<');
    if (start == Text::npos) break;
    html.remove_prefix(start + 1);
    if (html.starts_with("!--")) {
      const auto end = html.find("-->");
      if (end == Text::npos) break;
      html.remove_prefix(end + 3);
      continue;
    }
    const auto split = html.find_first_of(" \t\r\n/>", html.starts_with('/') ? 1 : 0);
    if (split == Text::npos) break;
    const auto tag = html.substr(0, split);
    if (equals_ci(tag, "/head") || equals_ci(tag, "body")) break;
    html.remove_prefix(split);
    bool description = false;
    Text content;
    while (!html.empty() && html.front() != '>') {
      const auto name_start = html.find_first_not_of(" \t\r\n/");
      if (name_start == Text::npos) return {};
      html.remove_prefix(name_start);
      if (html.front() == '>') break;
      const auto name_end = html.find_first_of(" \t\r\n=>");
      if (name_end == Text::npos || name_end == 0) return {};
      const Text name = html.substr(0, name_end);
      html.remove_prefix(name_end);
      while (!html.empty() && whitespace(html.front())) html.remove_prefix(1);
      if (html.empty() || html.front() != '=') continue;
      html.remove_prefix(1);
      while (!html.empty() && whitespace(html.front())) html.remove_prefix(1);
      if (html.empty()) return {};
      const bool quoted = html.front() == '"' || html.front() == '\'';
      const auto end = quoted ? html.find(html.front(), 1) : html.find_first_of(" \t\r\n>");
      if (end == Text::npos) return {};
      const Text value = html.substr(quoted ? 1 : 0, end - (quoted ? 1 : 0));
      html.remove_prefix(end + quoted);
      if (equals_ci(name, "name")) description = equals_ci(value, "description");
      if (equals_ci(name, "content")) content = value;
    }
    if (html.empty()) break;
    if (equals_ci(tag, "meta") && description && !trim(content).empty()) return trim(content);
    html.remove_prefix(1);
    if (equals_ci(tag, "script") || equals_ci(tag, "style") || equals_ci(tag, "title") ||
        equals_ci(tag, "template") || equals_ci(tag, "noscript")) {
      while (true) {
        const auto end = html.find("</");
        if (end == Text::npos) return {};
        html.remove_prefix(end + 2);
        if (html.size() > tag.size() && equals_ci(html.substr(0, tag.size()), tag) &&
            (html[tag.size()] == '>' || whitespace(html[tag.size()]))) {
          const auto close = html.find('>');
          if (close == Text::npos) return {};
          html.remove_prefix(close + 1);
          break;
        }
      }
    }
  }
  return {};
}
}
