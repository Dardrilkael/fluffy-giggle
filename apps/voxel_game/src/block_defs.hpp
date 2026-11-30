// apps/voxel_game - block_defs.hpp: the one per-block property table.
//
// Milestone 3: block behavior is DATA, indexed by the compact Block ID, not
// a switch statement rediscovered at each call site. The mesher's occlusion
// rules, the collision view, the dig calculation, drops and the material
// sounds all read these rows. Content lives here; the generic dig/wear rules
// live in ws::gameplay (tool_capabilities.hpp, inventory.hpp).
//
// FIELD NOTES
//   solid        - the pre-table is_solid(): meshing/collision occupancy.
//   occludes     - hides a NEIGHBOR's face. Cut-out blocks (leaves, glass,
//                  ice) are solid but do not occlude, so the opaque block
//                  behind them keeps its face.
//   collides     - the character controller's occupancy. Same set as solid
//                  today; kept separate so a future non-colliding foliage
//                  block is a table edit, not a physics change.
//   render_class - opaque / cutout / liquid draw behavior.
//   mining_group - the PREFERRED tool (speed). Requires no drop by itself.
//   requires_tool- drops are gated on the right group at mining_level.
//   hardness     - seconds-ish; < 0 unmineable (air, water), 0 instant.
//   drop         - what a harvested block puts in the inventory.
//   emitted_light- declared for milestone 7, all zero, never read yet.
//
// DROP PLACEHOLDERS: blocks with no item of their own yet (gravel, clay,
// snow, ice, sandstone, mud, mossy_stone, red_sand, basalt, peat) keep the
// pre-table fallback of one dirt. That is the old block_drop() default made
// explicit, not a new rule - the item vocabulary is milestone 8 content.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <ws/gameplay/tool_capabilities.hpp>

#include "inventory.hpp"
#include "world.hpp"

namespace voxel {

// The r2d 0xRRGGBBAA packing, spelled here so the table stays UI-free.
[[nodiscard]] constexpr std::uint32_t rgba8(std::uint8_t r, std::uint8_t g,
                                            std::uint8_t b,
                                            std::uint8_t a = 255) noexcept {
  return (static_cast<std::uint32_t>(r) << 24) |
         (static_cast<std::uint32_t>(g) << 16) |
         (static_cast<std::uint32_t>(b) << 8) |
         static_cast<std::uint32_t>(a);
}

enum class RenderClass : std::uint8_t { opaque, cutout, liquid };

// Material sound families; the app synthesizes one tock per family, so no
// audio assets are involved. break/place share a family per block but stay
// separate fields so a future block can differ.
enum class SoundId : std::uint8_t { none, stone, wood, earth, glass, foliage };

struct BlockDef {
  bool solid = false;
  bool occludes = false;
  bool collides = false;
  RenderClass render_class = RenderClass::opaque;
  ws::gameplay::ToolGroup mining_group = ws::gameplay::ToolGroup::none;
  std::uint8_t mining_level = 0;
  float hardness = -1.0f;
  bool requires_tool = false;
  Item drop = Item::dirt;
  std::uint8_t drop_count = 0;
  SoundId break_sound = SoundId::none;
  SoundId place_sound = SoundId::none;
  std::uint8_t emitted_light = 0;
  std::uint32_t tint = 0;
};

inline constexpr std::size_t kBlockCount =
    static_cast<std::size_t>(Block::count_);

inline constexpr std::array<BlockDef, kBlockCount> kBlockDefs{{
    {},  // air - the defaults ARE air: not solid, unmineable, no drop

    {.solid = true, .occludes = true, .collides = true,  // grass
     .mining_group = ws::gameplay::ToolGroup::shovel, .hardness = 0.9f,
     .drop = Item::grass, .drop_count = 1,
     .break_sound = SoundId::earth, .place_sound = SoundId::earth,
     .tint = rgba8(106, 170, 64)},

    {.solid = true, .occludes = true, .collides = true,  // dirt
     .mining_group = ws::gameplay::ToolGroup::shovel, .hardness = 0.75f,
     .drop = Item::dirt, .drop_count = 1,
     .break_sound = SoundId::earth, .place_sound = SoundId::earth,
     .tint = rgba8(134, 96, 67)},

    {.solid = true, .occludes = true, .collides = true,  // stone
     .mining_group = ws::gameplay::ToolGroup::pickaxe, .mining_level = 1,
     .hardness = 7.5f, .requires_tool = true,
     .drop = Item::cobblestone, .drop_count = 1,
     .break_sound = SoundId::stone, .place_sound = SoundId::stone,
     .tint = rgba8(125, 125, 130)},

    {.solid = true, .occludes = true, .collides = true,  // wood
     .mining_group = ws::gameplay::ToolGroup::axe, .hardness = 3.0f,
     .drop = Item::wood, .drop_count = 1,
     .break_sound = SoundId::wood, .place_sound = SoundId::wood,
     .tint = rgba8(106, 82, 51)},

    {.solid = true, .occludes = true, .collides = true,  // sand
     .mining_group = ws::gameplay::ToolGroup::shovel, .hardness = 0.75f,
     .drop = Item::sand, .drop_count = 1,
     .break_sound = SoundId::earth, .place_sound = SoundId::earth,
     .tint = rgba8(218, 210, 158)},

    {.render_class = RenderClass::liquid,  // water - never mined
     .tint = rgba8(50, 104, 170)},

    {.solid = true, .occludes = true, .collides = true,  // cobblestone
     .mining_group = ws::gameplay::ToolGroup::pickaxe, .mining_level = 1,
     .hardness = 10.0f, .requires_tool = true,
     .drop = Item::cobblestone, .drop_count = 1,
     .break_sound = SoundId::stone, .place_sound = SoundId::stone,
     .tint = rgba8(105, 105, 110)},

    {.solid = true, .occludes = true, .collides = true,  // planks
     .mining_group = ws::gameplay::ToolGroup::axe, .hardness = 3.0f,
     .drop = Item::planks, .drop_count = 1,
     .break_sound = SoundId::wood, .place_sound = SoundId::wood,
     .tint = rgba8(164, 126, 83)},

    {.solid = true, .occludes = true, .collides = true,  // bricks
     .mining_group = ws::gameplay::ToolGroup::pickaxe, .mining_level = 1,
     .hardness = 10.0f, .requires_tool = true,
     .drop = Item::bricks, .drop_count = 1,
     .break_sound = SoundId::stone, .place_sound = SoundId::stone,
     .tint = rgba8(174, 76, 61)},

    {.solid = true, .collides = true,  // glass - cut-out, no occlusion
     .render_class = RenderClass::cutout, .hardness = 0.45f,
     .drop = Item::glass, .drop_count = 1,
     .break_sound = SoundId::glass, .place_sound = SoundId::glass,
     .tint = rgba8(160, 210, 220, 190)},

    {.solid = true, .collides = true,  // leaves - cut-out, hand-harvested
     .render_class = RenderClass::cutout, .hardness = 0.3f,
     .drop = Item::leaves, .drop_count = 1,
     .break_sound = SoundId::foliage, .place_sound = SoundId::foliage,
     .tint = rgba8(65, 125, 55)},

    {.solid = true, .occludes = true, .collides = true,  // coal_ore
     .mining_group = ws::gameplay::ToolGroup::pickaxe, .mining_level = 1,
     .hardness = 15.0f, .requires_tool = true,
     .drop = Item::coal, .drop_count = 1,
     .break_sound = SoundId::stone, .place_sound = SoundId::stone,
     .tint = rgba8(45, 45, 48)},

    {.solid = true, .occludes = true, .collides = true,  // iron_ore - tier 2
     .mining_group = ws::gameplay::ToolGroup::pickaxe, .mining_level = 2,
     .hardness = 15.0f, .requires_tool = true,
     .drop = Item::iron_ore, .drop_count = 1,
     .break_sound = SoundId::stone, .place_sound = SoundId::stone,
     .tint = rgba8(170, 125, 95)},

    {.solid = true, .occludes = true, .collides = true,  // gravel
     .mining_group = ws::gameplay::ToolGroup::shovel, .hardness = 0.9f,
     .drop = Item::dirt, .drop_count = 1,  // placeholder, see header note
     .break_sound = SoundId::earth, .place_sound = SoundId::earth,
     .tint = rgba8(130, 125, 118)},

    {.solid = true, .occludes = true, .collides = true,  // clay
     .mining_group = ws::gameplay::ToolGroup::shovel, .hardness = 0.9f,
     .drop = Item::dirt, .drop_count = 1,  // placeholder
     .break_sound = SoundId::earth, .place_sound = SoundId::earth,
     .tint = rgba8(150, 120, 92)},

    {.solid = true, .occludes = true, .collides = true,  // snow
     .mining_group = ws::gameplay::ToolGroup::shovel, .hardness = 0.3f,
     .drop = Item::dirt, .drop_count = 1,  // placeholder
     .break_sound = SoundId::earth, .place_sound = SoundId::earth,
     .tint = rgba8(235, 240, 245)},

    {.solid = true, .collides = true,  // ice - cut-out like glass
     .render_class = RenderClass::cutout, .hardness = 0.75f,
     .drop = Item::dirt, .drop_count = 1,  // placeholder
     .break_sound = SoundId::glass, .place_sound = SoundId::glass,
     .tint = rgba8(145, 190, 205)},

    {.solid = true, .occludes = true, .collides = true,  // sandstone
     .mining_group = ws::gameplay::ToolGroup::pickaxe, .mining_level = 1,
     .hardness = 4.0f, .requires_tool = true,
     .drop = Item::dirt, .drop_count = 1,  // placeholder
     .break_sound = SoundId::stone, .place_sound = SoundId::stone,
     .tint = rgba8(190, 150, 95)},

    {.solid = true, .occludes = true, .collides = true,  // mud
     .mining_group = ws::gameplay::ToolGroup::shovel, .hardness = 0.75f,
     .drop = Item::dirt, .drop_count = 1,  // placeholder
     .break_sound = SoundId::earth, .place_sound = SoundId::earth,
     .tint = rgba8(85, 76, 65)},

    {.solid = true, .occludes = true, .collides = true,  // mossy_stone
     .mining_group = ws::gameplay::ToolGroup::pickaxe, .mining_level = 1,
     .hardness = 7.5f, .requires_tool = true,
     .drop = Item::dirt, .drop_count = 1,  // placeholder
     .break_sound = SoundId::stone, .place_sound = SoundId::stone,
     .tint = rgba8(90, 120, 78)},

    {.solid = true, .occludes = true, .collides = true,  // red_sand
     .mining_group = ws::gameplay::ToolGroup::shovel, .hardness = 0.75f,
     .drop = Item::dirt, .drop_count = 1,  // placeholder
     .break_sound = SoundId::earth, .place_sound = SoundId::earth,
     .tint = rgba8(190, 105, 65)},

    {.solid = true, .occludes = true, .collides = true,  // basalt
     .mining_group = ws::gameplay::ToolGroup::pickaxe, .mining_level = 1,
     .hardness = 6.0f, .requires_tool = true,
     .drop = Item::dirt, .drop_count = 1,  // placeholder
     .break_sound = SoundId::stone, .place_sound = SoundId::stone,
     .tint = rgba8(65, 66, 72)},

    {.solid = true, .occludes = true, .collides = true,  // peat
     .mining_group = ws::gameplay::ToolGroup::shovel, .hardness = 0.75f,
     .drop = Item::dirt, .drop_count = 1,  // placeholder
     .break_sound = SoundId::earth, .place_sound = SoundId::earth,
     .tint = rgba8(105, 85, 64)},
}};

static_assert(kBlockDefs.size() == kBlockCount,
              "every Block row needs a definition");

// Out-of-range IDs read as air rather than indexing past the table.
[[nodiscard]] constexpr const BlockDef& block_def(Block block) noexcept {
  const auto index = static_cast<std::size_t>(block);
  return kBlockDefs[index < kBlockCount ? index : 0];
}

// The dig rule's input, straight from the row.
[[nodiscard]] constexpr ws::gameplay::DigTarget dig_target(
    Block block) noexcept {
  const auto& def = block_def(block);
  return {def.hardness, def.mining_group, def.mining_level,
          def.requires_tool};
}

}  // namespace voxel
