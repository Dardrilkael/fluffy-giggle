#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "item_localization.hpp"
#include "localized_font.hpp"
#include "settings_menu.hpp"
#include "ui_theme.hpp"

namespace {

using voxel::Language;
using voxel::strings::Id;
using voxel::strings::Locale;

struct LocaleGuard {
  Locale previous = voxel::strings::get_locale();
  ~LocaleGuard() { voxel::strings::set_locale(previous); }
};

[[nodiscard]] bool valid_utf8(std::string_view bytes) {
  std::size_t index = 0;
  while (index < bytes.size()) {
    const auto lead = static_cast<unsigned char>(bytes[index++]);
    if (lead < 0x80) continue;
    int continuation = 0;
    unsigned int codepoint = 0;
    if ((lead & 0xE0) == 0xC0) {
      continuation = 1;
      codepoint = lead & 0x1F;
      if (codepoint < 2) return false;  // overlong two-byte sequence
    } else if ((lead & 0xF0) == 0xE0) {
      continuation = 2;
      codepoint = lead & 0x0F;
    } else if ((lead & 0xF8) == 0xF0) {
      continuation = 3;
      codepoint = lead & 0x07;
    } else {
      return false;
    }
    if (index + static_cast<std::size_t>(continuation) > bytes.size()) {
      return false;
    }
    for (int i = 0; i < continuation; ++i) {
      const auto next = static_cast<unsigned char>(bytes[index++]);
      if ((next & 0xC0) != 0x80) return false;
      codepoint = (codepoint << 6) | (next & 0x3F);
    }
    if ((continuation == 2 && codepoint < 0x800) ||
        (continuation == 3 && codepoint < 0x10000) ||
        codepoint > 0x10FFFF || (codepoint >= 0xD800 && codepoint <= 0xDFFF)) {
      return false;
    }
  }
  return true;
}

TEST_CASE("localization: every generated string is nonempty valid UTF-8") {
  LocaleGuard guard;
  REQUIRE(voxel::strings::kLocales.size() == 2);
  CHECK(voxel::strings::kLocales[0] == Locale::en);
  CHECK(voxel::strings::kLocales[1] == Locale::pt_BR);
  for (const Locale locale : voxel::strings::kLocales) {
    for (std::size_t i = 0; i < voxel::strings::kCount; ++i) {
      const auto id = static_cast<Id>(i);
      const char* value = voxel::strings::get(locale, id);
      CAPTURE(locale);
      CAPTURE(i);
      REQUIRE(value != nullptr);
      CHECK(value[0] != '\0');
      CHECK(valid_utf8(value));
    }
  }
}

TEST_CASE("localization: locale selection, fallback and Portuguese text") {
  LocaleGuard guard;
  voxel::text::use_language(Language::english);
  CHECK(std::string_view{voxel::text::get(Id::settings_title)} == "SETTINGS");
  voxel::text::use_language(Language::portuguese_brazil);
  CHECK(std::string_view{voxel::text::get(Id::settings_title)} ==
        "CONFIGURAÇÕES");
  CHECK(voxel::text::language_of(voxel::strings::get_locale()) ==
        Language::portuguese_brazil);
  CHECK(std::string_view{voxel::text::item_name(voxel::Item::iron_ore)} ==
        "minério de ferro");
  CHECK(std::string_view{voxel::text::item_name(static_cast<voxel::Item>(255))} ==
        "item");

  // Unknown enum values degrade to English rather than indexing arbitrary data.
  CHECK(std::string_view{voxel::strings::get(static_cast<Locale>(255),
                                             Id::settings_title)} == "SETTINGS");
  CHECK(std::string_view{voxel::strings::get(
            static_cast<Id>(voxel::strings::kCount))}.empty());
}

TEST_CASE("localization: formatting keeps translations and terminates buffers") {
  LocaleGuard guard;
  voxel::text::use_language(Language::portuguese_brazil);
  CHECK(voxel::text::format(Id::entry_page_format, 2, 5) == "PÁGINA 2 / 5");
  CHECK(voxel::text::format(Id::browser_delete_format, "Mundo") ==
        "Excluir 'Mundo'? Somente os arquivos registrados no manifesto do mundo serão removidos.");

  std::array<char, 96> details{};
  CHECK(std::string_view{voxel::text::format_to(
            details, Id::entry_world_details_format, 42u, "NUNCA JOGADO")} ==
        "SEED 42  |  ÚLTIMA PARTIDA NUNCA JOGADO");
  std::array<char, 8> short_buffer{};
  (void)voxel::text::format_to(short_buffer, Id::entry_page_format, 123, 456);
  CHECK(short_buffer.back() == '\0');
  CHECK(valid_utf8(short_buffer.data()));

  char paint_buffer[64]{};
  CHECK(std::string_view{voxel::text::format_to(
            paint_buffer, Id::crafting_ready_count_format, 3, 7)} ==
        "3 / 7 DISPONÍVEIS");
  CHECK(std::string_view{voxel::text::format_to(
            Locale::en, paint_buffer, Id::crafting_ready_count_format, 3, 7)} ==
        "3 / 7 READY");

  std::array<char, 11> split_accent{};
  (void)voxel::text::format_to(Locale::pt_BR, split_accent, Id::settings_title);
  CHECK(std::string_view{split_accent.data()} == "CONFIGURA");
  CHECK(valid_utf8(split_accent.data()));
  char split_accent_c[11]{};
  (void)voxel::text::format_to(Locale::pt_BR, split_accent_c,
                               Id::settings_title);
  CHECK(std::string_view{split_accent_c} == "CONFIGURA");
  CHECK(valid_utf8(split_accent_c));
}

TEST_CASE("localization: accented headings bypass the ASCII pixel font") {
  CHECK(voxel::ui_theme::block_text_supports("SETTINGS"));
  CHECK(voxel::ui_theme::block_text_supports("PAUSADO"));
  CHECK(voxel::ui_theme::block_text_supports("SELECIONAR MUNDO"));
  CHECK_FALSE(voxel::ui_theme::block_text_supports("CONFIGURAÇÕES"));
}

TEST_CASE("localization: development locale aliases are explicit and bounded") {
  LocaleGuard guard;
  for (const char* alias : {"pt", "pt-BR", "pt_BR", "pt-br"}) {
    voxel::text::use_locale(alias);
    CHECK(voxel::strings::get_locale() == Locale::pt_BR);
  }
  const char* english_aliases[] = {nullptr, "", "en", "pt-PT", "fr", "invalid"};
  for (const char* alias : english_aliases) {
    voxel::text::use_locale(alias);
    CHECK(voxel::strings::get_locale() == Locale::en);
  }
}

[[nodiscard]] std::uint32_t next_codepoint(const char*& bytes) {
  const auto lead = static_cast<unsigned char>(*bytes++);
  if (lead < 0x80) return lead;
  std::uint32_t codepoint = 0;
  int continuation = 0;
  if ((lead & 0xE0) == 0xC0) {
    codepoint = lead & 0x1F;
    continuation = 1;
  } else if ((lead & 0xF0) == 0xE0) {
    codepoint = lead & 0x0F;
    continuation = 2;
  } else {
    codepoint = lead & 0x07;
    continuation = 3;
  }
  for (int i = 0; i < continuation; ++i) {
    codepoint = (codepoint << 6) |
                (static_cast<unsigned char>(*bytes++) & 0x3F);
  }
  return codepoint;
}

TEST_CASE("localization: real face stack carries every shipped glyph") {
  // r2d's default-font loader requires a running App. A hand-built base with
  // a real fallback glyph still accepts the exact same lazy OS face stack.
  std::array<ws::ui::r2d::Font::Glyph, 96> glyphs{};
  glyphs.back().advance = 8.0f;
  ws::ui::r2d::Font font(16.0f, 20.0f, glyphs.data(),
                         static_cast<std::uint32_t>(glyphs.size()));
  REQUIRE(voxel::add_localized_font_face(font));
  voxel::prepare_localized_font(font);
  bool saw_accent = false;
  for (const Locale locale : voxel::strings::kLocales) {
    for (std::size_t i = 0; i < voxel::strings::kCount; ++i) {
      const auto id = static_cast<Id>(i);
      const char* bytes = voxel::strings::get(locale, id);
      while (*bytes != '\0') {
        const std::uint32_t codepoint = next_codepoint(bytes);
        CAPTURE(locale);
        CAPTURE(i);
        CAPTURE(codepoint);
        CHECK(font.find_glyph(codepoint) != nullptr);
        saw_accent = saw_accent || codepoint > 126;
      }
      // The second preparation is the runtime-switch path: no pending glyph
      // should remain, and no already-baked glyph should be queued again.
      CHECK(ws::ui::r2d::font_request_text(
                font, voxel::strings::get(locale, id)) == 0);
    }
  }
  CHECK(saw_accent);
  for (const Locale locale : voxel::strings::kLocales) {
    for (const Id id : {Id::settings_slider_hint, Id::inventory_footer,
                        Id::crafting_footer, Id::entry_create_world,
                        Id::entry_import_legacy, Id::entry_rename_world,
                        Id::entry_delete_world, Id::entry_generate_preview,
                        Id::entry_open_saved_preview, Id::entry_play_world,
                        Id::entry_quit_game, Id::entry_randomize,
                        Id::entry_previous, Id::entry_next, Id::pause_resume,
                        Id::pause_quit}) {
      const std::string fit = voxel::ui_theme::ellipsize(
          font, voxel::strings::get(locale, id), 140.0f);
      CAPTURE(locale);
      CAPTURE(id);
      CHECK(valid_utf8(fit));
      CHECK(font.measure_text(fit.c_str()) <= 140.0f);
    }
  }
  // Headless baking proves metrics and face coverage, not rendered pixels.
}

TEST_CASE("localization: language control fits the panel at supported aspects") {
  for (const auto& frame : {std::array{800.0f, 600.0f},
                            std::array{1280.0f, 720.0f},
                            std::array{1920.0f, 1080.0f}}) {
    const auto control = voxel::settings_menu::language_control(frame[0], frame[1]);
    const float panel_x = (frame[0] - voxel::settings_menu::kPanelWidth) * 0.5f;
    const float panel_y = (frame[1] - voxel::settings_menu::kPanelHeight) * 0.5f;
    CHECK(control.x >= panel_x);
    CHECK(control.y >= panel_y);
    CHECK(control.x + control.w <= panel_x + voxel::settings_menu::kPanelWidth);
    CHECK(control.y + control.h <= panel_y + voxel::settings_menu::kPanelHeight);
    for (const auto& slider : voxel::settings_menu::layout(frame[0], frame[1])) {
      CHECK(slider.bounds.y + slider.bounds.h + 12.0f < control.y);
    }
  }
}

}  // namespace
