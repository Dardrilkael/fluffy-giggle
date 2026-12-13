// Player-visible text is generated from res/values*/strings.xml. Gameplay
// item IDs and recipes remain numeric; only their presentation passes here.
#pragma once

#include <array>
#include <cstddef>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>

#include "settings.hpp"
#include "voxel_strings.hpp"

namespace voxel::text {

namespace detail {

// snprintf can truncate between the bytes of a codepoint. Paint buffers are
// fixed-size, so discard only that incomplete final codepoint.
inline void finish_format(char* buffer, std::size_t capacity,
                          int written) noexcept {
  buffer[capacity - 1] = '\0';
  if (written < 0 || static_cast<std::size_t>(written) < capacity) return;
  const std::size_t length = capacity - 1;
  if (length == 0) return;
  std::size_t lead = length - 1;
  const auto continuation = [](unsigned char byte) {
    return (byte & 0xC0u) == 0x80u;
  };
  while (lead > 0 &&
         continuation(static_cast<unsigned char>(buffer[lead]))) {
    --lead;
  }
  const auto byte = static_cast<unsigned char>(buffer[lead]);
  const std::size_t sequence =
      (byte & 0x80u) == 0 ? 1 : (byte & 0xE0u) == 0xC0u ? 2
      : (byte & 0xF0u) == 0xE0u                            ? 3
                                                           : 4;
  if (lead + sequence > length) buffer[lead] = '\0';
}

}  // namespace detail

[[nodiscard]] inline const char* get(strings::Id id) noexcept {
  return strings::get(id);
}

[[nodiscard]] inline const char* get(strings::Locale locale,
                                     strings::Id id) noexcept {
  return strings::get(locale, id);
}

// Occasional statuses/dialogs own their result. Paint paths use format_to
// below, so steady frames do not allocate merely to localize a label.
template <typename... Args>
[[nodiscard]] std::string format(strings::Locale locale, strings::Id id,
                                 Args&&... args) {
  const char* pattern = strings::get(locale, id);
  const int length = std::snprintf(nullptr, 0, pattern,
                                   std::forward<Args>(args)...);
  if (length < 0) return pattern;
  std::string out(static_cast<std::size_t>(length), '\0');
  (void)std::snprintf(out.data(), out.size() + 1, pattern,
                      std::forward<Args>(args)...);
  return out;
}

template <typename... Args>
[[nodiscard]] std::string format(strings::Id id, Args&&... args) {
  return format(strings::get_locale(), id, std::forward<Args>(args)...);
}

template <std::size_t N, typename... Args>
const char* format_to(strings::Locale locale, std::array<char, N>& buffer,
                      strings::Id id, Args&&... args) noexcept {
  static_assert(N > 0);
  const int written =
      std::snprintf(buffer.data(), buffer.size(), strings::get(locale, id),
                    std::forward<Args>(args)...);
  detail::finish_format(buffer.data(), buffer.size(), written);
  return buffer.data();
}

template <std::size_t N, typename... Args>
const char* format_to(std::array<char, N>& buffer, strings::Id id,
                      Args&&... args) noexcept {
  return format_to(strings::get_locale(), buffer, id,
                   std::forward<Args>(args)...);
}

template <std::size_t N, typename... Args>
const char* format_to(strings::Locale locale, char (&buffer)[N],
                      strings::Id id, Args&&... args) noexcept {
  static_assert(N > 0);
  const int written = std::snprintf(buffer, N, strings::get(locale, id),
                                    std::forward<Args>(args)...);
  detail::finish_format(buffer, N, written);
  return buffer;
}

template <std::size_t N, typename... Args>
const char* format_to(char (&buffer)[N], strings::Id id,
                      Args&&... args) noexcept {
  return format_to(strings::get_locale(), buffer, id,
                   std::forward<Args>(args)...);
}

[[nodiscard]] inline strings::Locale locale_of(Language language) noexcept {
  return language == Language::portuguese_brazil ? strings::Locale::pt_BR
                                                 : strings::Locale::en;
}

inline void use_language(Language language) noexcept {
  strings::set_locale(locale_of(language));
}

[[nodiscard]] inline Language language_of(strings::Locale locale) noexcept {
  return locale == strings::Locale::pt_BR ? Language::portuguese_brazil
                                          : Language::english;
}

// Unknown or absent development overrides retain English. Persisted language
// values go through use_language instead of accepting arbitrary aliases.
inline void use_locale(const char* name) noexcept {
  const std::string_view value = name != nullptr ? name : "";
  use_language(value == "pt" || value == "pt-BR" || value == "pt_BR" ||
                       value == "pt-br"
                   ? Language::portuguese_brazil
                   : Language::english);
}

}  // namespace voxel::text
