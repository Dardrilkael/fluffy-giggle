// apps/voxel_game - screens.cpp: the per-state frame bodies. See
// screens.hpp.
#include "screens.hpp"

#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <utility>

#include <ws/core/log.hpp>

#include "accessibility.hpp"
#include "audio_bridge.hpp"
#include "localization.hpp"
#include "terrain_world_io.hpp"
#include "terrain_world_profile.hpp"

namespace voxel::screens {
namespace r2d = ws::ui::r2d;
namespace r3d = ws::ui::r3d;

namespace {

void draw_world_behind_ui(const Context& context, float frame_width,
                          float frame_height) {
  r2d::begin();  // the 2D epoch: records first, paints first
  r2d::set_layer(0);
  r2d::draw_quad(0.0f, 0.0f, frame_width, frame_height,
                 r2d::rgba(135, 196, 250));
  r2d::end();
  const auto cam = voxel::begin_scene(
      context.session->player(), context.settings->fov_degrees,
      context.settings->render_distance, context.shadow_flags->cast);
  voxel::draw_world(*context.renderer, *context.terrain_atlas, cam,
                    frame_width / frame_height, nullptr,
                    context.shadow_flags->cast,
                    context.shadow_flags->receive,
                    &context.session->world());
  r2d::end();
}

void draw_hud_layer(const hud::HudContext& hud, const r2d::Font& font,
                    float frame_width, float frame_height, float ui_scale) {
  const auto view = accessibility::ui_view(frame_width, frame_height, ui_scale);
  r2d::begin(view.camera());
  r2d::set_layer(10);
  hud::draw(hud, font, view.width, view.height);
  r2d::end();
}

// --- the entry screen's own pieces -------------------------------------------

void refresh_preview_texture(const Context& context) {
  const auto files = terrain_world_io::generated_map_files();
  const auto& selected_path = *context.combined_rgb ? files.rgb_preview
                                                   : files.channel_preview;
  const auto new_texture =
      r2d::load_texture(selected_path.string().c_str());
  if (new_texture.id == 0) {
    throw std::runtime_error(
        "could not upload selected terrain preview texture");
  }
  if (context.preview_texture->id != 0) {
    r2d::destroy_texture(*context.preview_texture);
  }
  *context.preview_texture = new_texture;
}

void request_selected_world(const Context& context) {
  const auto* selected = context.worlds->selected();
  if (selected == nullptr) return;
  // The app starts terrain preparation only after this serialized catalog write
  // completes. The later save worker therefore cannot race this manifest update.
  if (context.worlds->mark_played(selected->id)) {
    context.loader->clear_status_active();
    *context.play_requested = true;
  }
  (void)context.input->take_click();
  context.input->reset_look();
}

[[nodiscard]] voxel::persistence::WorldIdentity entry_identity(
    const Context& context) {
  return {context.loader->seed(), terrain_world_profile::kGeneratorVersion,
          terrain_world_profile::kContentVersion};
}

void execute_entry_action(const Context& context,
                           menu_ui::EntryAction action) {
  using Kind = menu_ui::EntryAction::Kind;
  switch (action.kind) {
    case Kind::TabRaw:
    case Kind::TabRgb:
      *context.combined_rgb = action.kind == Kind::TabRgb;
      if (*context.preview_loaded) {
        try {
          refresh_preview_texture(context);
        } catch (const std::exception& exception) {
          context.loader->set_status(text::format(
              strings::Id::entry_preview_switch_failed_format, exception.what()));
        }
      }
      break;
    case Kind::SeedDec: context.loader->nudge_seed(-1); break;
    case Kind::SeedInc: context.loader->nudge_seed(+1); break;
    case Kind::SeedRandom: context.loader->randomize_seed(); break;
    case Kind::Generate: context.loader->start_generation(); break;
    case Kind::LoadSaved:
      try {
        load_saved_preview(
            context, text::get(strings::Id::entry_saved_preview_ready));
      } catch (const std::exception& exception) {
        context.loader->set_status(text::format(
            strings::Id::entry_saved_preview_failed_format, exception.what()));
      }
      break;
    case Kind::Play: request_selected_world(context); break;
    case Kind::ClosePreview: *context.preview_loaded = false; break;
    case Kind::SelectWorld:
      if (context.worlds->select(action.id)) {
        if (const auto* world = context.worlds->selected()) {
          context.loader->set_seed(world->seed);
          *context.world_name = world->name;
        }
      }
      break;
    case Kind::WorldPrevious:
      *context.world_page = std::max(0, *context.world_page - 1);
      break;
    case Kind::WorldNext: ++*context.world_page; break;
    case Kind::CreateWorld:
      context.loader->clear_status_active();
      (void)context.worlds->create(*context.world_name,
                                   entry_identity(context));
      break;
    case Kind::ImportLegacy:
      context.loader->clear_status_active();
      (void)context.worlds->import_legacy(*context.world_name,
                                          entry_identity(context));
      break;
    case Kind::RenameWorld:
      if (const auto* world = context.worlds->selected()) {
        context.loader->clear_status_active();
        (void)context.worlds->rename(world->id, *context.world_name);
      }
      break;
    case Kind::DeleteWorld:
      if (const auto* world = context.worlds->selected()) {
        context.loader->clear_status_active();
        (void)context.worlds->request_delete(world->id);
      }
      break;
    case Kind::Quit: *context.quit_requested = true; break;
    case Kind::None: break;
  }
}

}  // namespace

void load_saved_preview(const Context& context, const char* ready_status) {
  context.loader->build_previews();
  refresh_preview_texture(context);
  *context.preview_loaded = true;
  context.loader->set_status(ready_status);
  ws::core::info("voxel: showing {} preview",
                 *context.combined_rgb ? "combined RGB"
                                       : "raw RGBA channels");
}

bool apply_overlay_keys(const Context& context, const input::Intents& intents) {
  const bool any = intents.toggle_pause || intents.toggle_settings ||
                   intents.toggle_inventory || intents.toggle_crafting;
  if (!any) return false;
  if (intents.toggle_pause) context.state->esc_pressed();
  if (intents.toggle_settings) context.state->toggle_settings();
  if (intents.toggle_inventory) context.state->toggle_inventory();
  if (intents.toggle_crafting) context.state->toggle_crafting();
  // Re-anchor the look accumulator ONLY on the pause toggle: while
  // paused, deltas were not accumulated but events kept arriving -
  // drop any motion the resume could otherwise read as one giant turn.
  if (intents.toggle_pause) context.input->reset_look();
  (void)context.input->take_click();
  return true;
}

void refresh_completed_preview(const Context& context) {
  try {
    refresh_preview_texture(context);
    *context.preview_loaded = true;
  } catch (const std::exception& exception) {
    context.loader->set_status(text::format(
        strings::Id::entry_preview_failed_format, exception.what()));
  }
}

void run_entry(const Context& context, float frame_width, float frame_height) {
  const auto view = accessibility::ui_view(frame_width, frame_height,
                                           context.settings->ui_scale);
  const float mouse_x = view.pointer_x(context.input->mouse_x());
  const float mouse_y = view.pointer_y(context.input->mouse_y());
  const auto& loader_status = context.loader->status();
  const auto& browser_status = context.worlds->status();
  const std::string& status = context.loader->status_active()
                                  ? loader_status : browser_status;
  menu_ui::EntryModel model{
      context.loader->generating(), *context.preview_loaded,
      *context.combined_rgb, context.loader->saved_map_available(),
      context.loader->seed(), &status};
  model.catalog_busy = context.worlds->busy() || *context.play_requested;
  model.selected_world = context.worlds->selected_id();
  model.world_name = *context.world_name;
  const int pages = std::max(1, static_cast<int>(
      (context.worlds->worlds().size() + 4) / 5));
  *context.world_page = std::clamp(*context.world_page, 0, pages - 1);
  model.world_page = *context.world_page;
  model.worlds.reserve(context.worlds->worlds().size());
  for (const auto& world : context.worlds->worlds()) {
    model.worlds.push_back({world.id, world.name, world.seed,
                            world.last_played_unix_seconds});
  }
  if (context.input->take_click()) {
    execute_entry_action(
        context, menu_ui::entry_click(model, view.width, view.height,
                                      mouse_x, mouse_y));
  }
  r2d::begin();
  r2d::set_layer(0);
  menu_ui::draw_entry_background(*context.preview_loaded, frame_width,
                                 frame_height);
  r2d::end();
  // The title screen is a 2D data-map viewer: no voxel world is
  // imported or rendered until the player selects PLAY WORLD.
  r2d::begin(view.camera());
  r2d::set_layer(10);
  menu_ui::draw_entry(model, *context.font, *context.preview_texture,
                      view.width, view.height, mouse_x, mouse_y);
  r2d::end();
}

void run_settings(const Context& context, const input::Intents& intents,
                  const hud::HudContext& hud, float frame_width,
                  float frame_height) {
  auto& navigation = *context.settings_navigation;
  auto view = accessibility::ui_view(frame_width, frame_height,
                                     context.settings->ui_scale);
  settings_menu::normalize(navigation, view.height);
  const Language old_language = context.settings->language;
  const ColorPalette old_palette = context.settings->color_palette;
  const bool old_reduced_motion = context.settings->reduced_motion;
  const float old_sensitivity = context.settings->mouse_sensitivity;
  if (context.input->take_click()) {
    const auto click = menu_ui::settings_click(
        view.width, view.height, view.pointer_x(context.input->mouse_x()),
        view.pointer_y(context.input->mouse_y()), navigation.scroll);
    if (click.control >= 0) navigation.focus = click.control;
    if (click.scroll_delta != 0) {
      settings_menu::scroll(navigation, click.scroll_delta, view.height);
    } else if (click.index == 0) {
      context.settings->mouse_sensitivity = click.value;
    } else if (click.index == 1) {
      context.settings->fov_degrees = click.value;
    } else if (click.index == 2) {
      context.settings->render_distance = click.value;
    } else if (click.activate) {
      settings_menu::adjust(*context.settings, click.control, 1);
    }
  }
  if (intents.menu_focus_delta != 0) {
    settings_menu::move_focus(navigation, intents.menu_focus_delta, view.height);
  }
  if (intents.menu_adjust != 0) {
    settings_menu::adjust(*context.settings, navigation.focus,
                          intents.menu_adjust);
  } else if (intents.menu_activate &&
             navigation.focus >= settings_menu::kSliderCount) {
    settings_menu::adjust(*context.settings, navigation.focus, 1);
  }
  settings_menu::normalize(navigation, view.height);
  if (context.settings->language != old_language) {
    text::use_language(context.settings->language);
    prepare_localized_font(*context.font);
  }
  if (context.settings->color_palette != old_palette) {
    ui_theme::apply_palette(context.settings->color_palette);
  }
  if (context.settings->reduced_motion != old_reduced_motion) {
    ui_theme::apply_reduced_motion(context.settings->reduced_motion);
  }
  if (context.settings->mouse_sensitivity != old_sensitivity) {
    context.session->player().set_mouse_sensitivity(
        context.settings->mouse_sensitivity);
  }
  // A scale change applies to both this frame's painting and hit coordinates.
  view = accessibility::ui_view(frame_width, frame_height,
                                context.settings->ui_scale);
  settings_menu::normalize(navigation, view.height);
  const float mouse_x = view.pointer_x(context.input->mouse_x());
  const float mouse_y = view.pointer_y(context.input->mouse_y());
  draw_world_behind_ui(context, frame_width, frame_height);
  draw_hud_layer(hud, *context.font, frame_width, frame_height,
                 context.settings->ui_scale);
  const menu_ui::SettingsValues values{
      context.settings->mouse_sensitivity, context.settings->fov_degrees,
      context.settings->render_distance, context.settings->language,
      context.settings->ui_scale, context.settings->color_palette,
      context.settings->captions, context.settings->reduced_motion,
      context.settings->toggle_mining, context.settings->toggle_sprint};
  r2d::begin(view.camera());
  r2d::set_layer(10);
  menu_ui::draw_settings(values, view.width, view.height, *context.font,
                         mouse_x, mouse_y, navigation.scroll, navigation.focus);
  r2d::end();
}

void run_paused(const Context& context, const hud::HudContext& hud,
                float frame_width, float frame_height) {
  const auto view = accessibility::ui_view(frame_width, frame_height,
                                           context.settings->ui_scale);
  const float mouse_x = view.pointer_x(context.input->mouse_x());
  const float mouse_y = view.pointer_y(context.input->mouse_y());
  // Consumes the menu frame's click (if any) against the layout.
  if (context.input->take_click()) {
    const int action = menu::click_action(view.width, view.height,
                                          mouse_x, mouse_y);
    if (action == 0) {  // resume: the ESC-toggle path, shared verbatim
      context.state->resume();
      context.input->reset_look();
    } else if (action == 1) {  // quit
      *context.quit_requested = true;
    }
  }
  draw_world_behind_ui(context, frame_width, frame_height);
  draw_hud_layer(hud, *context.font, frame_width, frame_height,
                 context.settings->ui_scale);
  r2d::begin(view.camera());
  r2d::set_layer(10);
  menu_ui::draw_pause(view.width, view.height, mouse_x, mouse_y, *context.font);
  r2d::end();
}

void run_inventory(const Context& context, const input::Intents& intents,
                   const hud::HudContext& hud, float frame_width,
                   float frame_height) {
  const auto view = accessibility::ui_view(frame_width, frame_height,
                                           context.settings->ui_scale);
  const float mouse_x = view.pointer_x(context.input->mouse_x());
  const float mouse_y = view.pointer_y(context.input->mouse_y());
  const bool inventory_view =
      context.state->current() == game::GameState::Inventory;
  if (context.state->current() == game::GameState::Crafting &&
      intents.craft_shortcut >= 0) {
    // F1/F2 and F4-F12 cover eleven recipes; F3 is diagnostics only.
    (void)context.session->craft(
        static_cast<std::size_t>(intents.craft_shortcut));
  }
  if (context.input->take_click()) {
    const auto click = menu_ui::inventory_click(
        inventory_view, view.width, view.height, mouse_x, mouse_y);
    using Kind = menu_ui::InventoryAction::Kind;
    if (click.kind == Kind::SelectHotbar) {
      context.session->select_hotbar(click.index);
    } else if (click.kind == Kind::SwapSlot) {
      context.session->inventory().swap_slots(
          static_cast<std::size_t>(context.session->hotbar()),
          static_cast<std::size_t>(click.index));
    } else if (click.kind == Kind::Craft) {
      (void)context.session->craft(static_cast<std::size_t>(click.index));
    }
  }
  // The panels are modal: do not move or edit the world while open.
  draw_world_behind_ui(context, frame_width, frame_height);
  draw_hud_layer(hud, *context.font, frame_width, frame_height,
                 context.settings->ui_scale);
  r2d::begin(view.camera());
  r2d::set_layer(10);
  menu_ui::draw_inventory(context.session->inventory(),
                          context.session->hotbar(), inventory_view,
                          *context.font, *context.tiles, view.width,
                          view.height, mouse_x, mouse_y);
  r2d::end();
}

float draw_world_frame(const Context& context, float frame_width,
                       float frame_height, perf::Counters* counters) {
  // --- the frame: sky (epoch 1) -> world (epoch 2) -> HUD (layer 10) ----
  r2d::begin();  // the 2D epoch: records first, paints first
  r2d::set_layer(0);
  r2d::draw_quad(0.0f, 0.0f, frame_width, frame_height,
                 r2d::rgba(135, 196, 250));
  r2d::end();

  const auto cam = voxel::begin_scene(
      context.session->player(), context.settings->fov_degrees,
      context.settings->render_distance, context.shadow_flags->cast);
  const auto draw_t0 = std::chrono::steady_clock::now();
  voxel::draw_world(*context.renderer, *context.terrain_atlas, cam,
                    frame_width / frame_height, counters,
                    context.shadow_flags->cast,
                    context.shadow_flags->receive,
                    &context.session->world());
  voxel::draw_target_outline(*context.target_outline,
                             context.session->target(),
                             context.settings->color_palette);
  voxel::draw_crack_overlay(context.renderer->crack_overlay(),
                            context.renderer->crack_textures(),
                            context.session->mining(),
                            context.session->target(),
                            context.settings->color_palette,
                            context.settings->reduced_motion);
  const auto draw_t1 = std::chrono::steady_clock::now();
  r2d::end();
  return perf::ms_since(draw_t0, draw_t1);
}

}  // namespace voxel::screens
