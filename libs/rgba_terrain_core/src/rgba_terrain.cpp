#include <ws/rgba_terrain_core/rgba_terrain.hpp>
#include <ws/rgba_terrain_core/world_sampler.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace ws::rgba_terrain_core {
namespace {

std::uint8_t channel_value(const Rgba8& pixel, Channel channel) {
    switch (channel) {
        case Channel::R: return pixel.r;
        case Channel::G: return pixel.g;
        case Channel::B: return pixel.b;
        case Channel::A: return pixel.a;
    }
    throw std::logic_error("invalid RGBA channel");
}

int find_role(const ChannelLayout& layout, ChannelRole role) {
    for (std::size_t i = 0; i < layout.channels.size(); ++i) {
        if (layout.channels[i] == role) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

std::uint8_t value_at(const Rgba8& pixel, int channel) {
    return channel < 0
        ? std::uint8_t{0}
        : channel_value(pixel, static_cast<Channel>(channel));
}

void validate_height_range(const TerrainSettings& settings) {
    if (!std::isfinite(settings.min_height) ||
        !std::isfinite(settings.max_height) ||
        settings.min_height < 0.0f ||
        settings.max_height < settings.min_height ||
        static_cast<double>(settings.max_height) >
            static_cast<double>(std::numeric_limits<std::uint32_t>::max())) {
        throw std::invalid_argument(
            "terrain height range must be finite, non-negative, ordered, "
            "and fit uint32");
    }
}

void validate_volume_settings(const TerrainSettings& settings) {
    validate_height_range(settings);
    if (settings.volume_height == 0) {
        throw std::invalid_argument("voxel volume height must be non-zero");
    }
    if (settings.max_height >= static_cast<float>(settings.volume_height)) {
        throw std::invalid_argument(
            "max_height must be smaller than volume_height");
    }
    if (settings.sea_level >= settings.volume_height) {
        throw std::invalid_argument(
            "sea_level must be inside the voxel volume");
    }
}

std::size_t checked_volume_size(std::size_t width, std::size_t depth,
                                std::size_t height) {
    if (width == 0 || depth == 0 || height == 0) {
        throw std::invalid_argument("voxel volume dimensions must be non-zero");
    }
    const auto limit = std::numeric_limits<std::size_t>::max();
    if (width > limit / depth) {
        throw std::length_error("voxel volume dimensions overflow size_t");
    }
    const std::size_t plane = width * depth;
    if (plane > limit / height) {
        throw std::length_error("voxel volume dimensions overflow size_t");
    }
    return plane * height;
}

}  // namespace

const Rgba8& RgbaImage::at(std::size_t x, std::size_t z) const {
    if (x >= width || z >= height) {
        throw std::out_of_range("RGBA pixel coordinate");
    }
    return pixels[z * width + x];
}

void RgbaImage::validate() const {
    if (width == 0 || height == 0) {
        throw std::invalid_argument("image dimensions must be non-zero");
    }
    if (width > std::numeric_limits<std::size_t>::max() / height ||
        width * height != pixels.size()) {
        throw std::invalid_argument(
            "RGBA pixel count does not match image dimensions");
    }
}

void ChannelLayout::validate() const {
    std::array<unsigned, 10> counts{};
    for (const ChannelRole role : channels) {
        const auto index = static_cast<std::size_t>(role);
        if (index >= counts.size()) {
            throw std::invalid_argument("channel layout contains an invalid role");
        }
        ++counts[index];
    }

    const bool height8 = counts[static_cast<std::size_t>(ChannelRole::Height8)] == 1;
    const bool height16 =
        counts[static_cast<std::size_t>(ChannelRole::Height16Msb)] == 1 &&
        counts[static_cast<std::size_t>(ChannelRole::Height16Lsb)] == 1;
    if (height8 == height16 ||
        counts[static_cast<std::size_t>(ChannelRole::Height8)] > 1 ||
        counts[static_cast<std::size_t>(ChannelRole::Height16Msb)] > 1 ||
        counts[static_cast<std::size_t>(ChannelRole::Height16Lsb)] > 1) {
        throw std::invalid_argument(
            "layout needs either one Height8 channel or exactly one "
            "Height16Msb/Height16Lsb pair");
    }

    for (std::size_t i = static_cast<std::size_t>(ChannelRole::MaterialId);
         i < counts.size(); ++i) {
        if (counts[i] > 1) {
            throw std::invalid_argument(
                "a channel role may only be assigned once");
        }
    }
}

const Voxel& VoxelVolume::at(std::size_t x, std::size_t y,
                             std::size_t z) const {
    if (x >= width || y >= height || z >= depth) {
        throw std::out_of_range("voxel coordinate");
    }
    return voxels[x + z * width + y * width * depth];
}

Voxel& VoxelVolume::at(std::size_t x, std::size_t y, std::size_t z) {
    if (x >= width || y >= height || z >= depth) {
        throw std::out_of_range("voxel coordinate");
    }
    return voxels[x + z * width + y * width * depth];
}

void VoxelVolume::validate() const {
    const std::size_t expected = checked_volume_size(width, depth, height);
    if (voxels.size() != expected) {
        throw std::invalid_argument(
            "voxel count does not match volume dimensions");
    }
}

TerrainColumns generate_columns(const RgbaImage& image,
                                const ChannelLayout& layout,
                                const TerrainSettings& settings) {
    image.validate();
    layout.validate();
    validate_height_range(settings);

    const int height8 = find_role(layout, ChannelRole::Height8);
    const int height_msb = find_role(layout, ChannelRole::Height16Msb);
    const int height_lsb = find_role(layout, ChannelRole::Height16Lsb);
    const int material = find_role(layout, ChannelRole::MaterialId);
    const int biome = find_role(layout, ChannelRole::BiomeId);
    const int water = find_role(layout, ChannelRole::WaterMask);
    const int density = find_role(layout, ChannelRole::Density);
    const int packed_flags = find_role(layout, ChannelRole::BiomeWaterFlags);
    const int material_features = find_role(layout, ChannelRole::MaterialFeatureFlags);
    if (packed_flags >= 0 && (biome >= 0 || water >= 0)) {
        throw std::invalid_argument(
            "biome_water_flags cannot be combined with separate biome_id or water_mask channels");
    }
    if (material_features >= 0 &&
        (material >= 0 || packed_flags >= 0 || biome < 0 || water >= 0)) {
        throw std::invalid_argument(
            "material_feature_flags requires biome_id and cannot be combined "
            "with separate material, legacy packed flags, or water channels");
    }

    TerrainColumns result{image.width, image.height, {}};
    result.columns.reserve(image.pixels.size());

    const double levels = height8 >= 0 ? 255.0 : 65535.0;
    const double height_span =
        static_cast<double>(settings.max_height) - settings.min_height;

    for (std::size_t z = 0; z < image.height; ++z) {
        for (std::size_t x = 0; x < image.width; ++x) {
            const Rgba8& pixel = image.at(x, z);
            const std::uint32_t encoded = height8 >= 0
                ? value_at(pixel, height8)
                : (static_cast<std::uint32_t>(value_at(pixel, height_msb)) << 8u) |
                      value_at(pixel, height_lsb);
            const double normalized = static_cast<double>(encoded) / levels;
            const double world_height =
                static_cast<double>(settings.min_height) +
                normalized * height_span;
            const auto height = static_cast<std::uint32_t>(
                std::floor(world_height + 0.5));

            const std::uint8_t combined = material_features >= 0
                ? value_at(pixel, material_features)
                : std::uint8_t{0};
            const std::uint8_t biome_id = material_features >= 0
                ? value_at(pixel, biome)
                : (packed_flags >= 0
                    ? static_cast<std::uint8_t>(
                          value_at(pixel, packed_flags) & 0x07u)
                    : (biome >= 0 ? value_at(pixel, biome)
                                  : settings.default_biome));
            const std::uint8_t feature_flags = material_features >= 0
                ? static_cast<std::uint8_t>(((combined >> 4u) & 0x0Fu) << 3u)
                : (packed_flags >= 0
                    ? static_cast<std::uint8_t>(
                          value_at(pixel, packed_flags) & 0xF8u)
                    : std::uint8_t{0});
            const std::uint8_t water_mask = material_features >= 0
                ? (biome_id == 0 ? std::uint8_t{255} : std::uint8_t{0})
                : (water >= 0 ? value_at(pixel, water) : std::uint8_t{0});
            const std::uint8_t material_id = material_features >= 0
                ? static_cast<std::uint8_t>(combined & 0x0Fu)
                : (material >= 0 ? value_at(pixel, material)
                                 : settings.default_material);

            result.columns.push_back(VoxelColumn{
                x, z, height, material_id, biome_id, water_mask,
                density >= 0 ? value_at(pixel, density)
                             : settings.solid_density,
                feature_flags,
            });
        }
    }
    return result;
}

VoxelVolume generate_voxel_volume(const TerrainColumns& columns,
                                  const TerrainSettings& settings) {
    validate_volume_settings(settings);
    if (columns.width == 0 || columns.depth == 0) {
        throw std::invalid_argument("terrain column dimensions must be non-zero");
    }
    if (columns.width > std::numeric_limits<std::size_t>::max() /
                            columns.depth ||
        columns.width * columns.depth != columns.columns.size()) {
        throw std::invalid_argument(
            "terrain column count does not match its dimensions");
    }

    VoxelVolume volume;
    volume.width = columns.width;
    volume.depth = columns.depth;
    volume.height = settings.volume_height;
    volume.voxels.resize(checked_volume_size(
        volume.width, volume.depth, volume.height));

    for (std::size_t z = 0; z < volume.depth; ++z) {
        for (std::size_t x = 0; x < volume.width; ++x) {
            const VoxelColumn& column =
                columns.columns[z * volume.width + x];
            if (column.x != x || column.z != z) {
                throw std::invalid_argument(
                    "terrain columns must be in row-major x/z order");
            }
            if (column.height >= volume.height) {
                throw std::invalid_argument(
                    "terrain column height lies outside the voxel volume");
            }
            if (column.has_inland_water &&
                (column.water_surface_height >= volume.height ||
                 column.water_surface_height <= column.height)) {
                throw std::invalid_argument(
                    "inland water surface must be above its bed and inside the voxel volume");
            }
        }
    }

    // Construct in Y/Z/X order: X is contiguous in the chosen volume layout.
    // This also makes each vertical layer a sequence of adjacent image pixels.
    for (std::size_t y = 0; y < volume.height; ++y) {
        for (std::size_t z = 0; z < volume.depth; ++z) {
            for (std::size_t x = 0; x < volume.width; ++x) {
                const VoxelColumn& column =
                    columns.columns[z * volume.width + x];
                Voxel voxel{};
                voxel.biome_id = column.biome_id;
                voxel.feature_flags = column.feature_flags;

                if (y <= column.height) {
                    voxel.kind = VoxelKind::Solid;
                    voxel.density = column.density;
                    if (y == column.height) {
                        voxel.material_id = column.material_id;
                    } else if (y + settings.subsurface_depth >= column.height) {
                        voxel.material_id = settings.subsurface_material;
                    } else {
                        voxel.material_id = settings.deep_material;
                    }
                } else if (column.has_inland_water &&
                           y <= column.water_surface_height) {
                    voxel.kind = VoxelKind::Water;
                    voxel.material_id = settings.water_material;
                    voxel.density = 255;
                } else if ((y <= settings.sea_level &&
                            (column.water_mask >= settings.water_threshold ||
                             ((column.feature_flags & 0x80u) != 0 &&
                              (column.feature_flags & 0x60u) == 0))) ||
                           (y == column.height + 1 &&
                            (column.feature_flags & 0x60u) != 0)) {
                    // Inland rivers and lakes receive a surface-water voxel
                    // immediately above their carved bed; ocean fill retains
                    // the existing global sea-level behavior.
                    voxel.kind = VoxelKind::Water;
                    voxel.material_id = settings.water_material;
                    voxel.density = 255;
                }

                volume.at(x, y, z) = voxel;
            }
        }
    }

    volume.validate();
    return volume;
}

VoxelVolume generate_voxel_volume(const RgbaImage& image,
                                  const ChannelLayout& layout,
                                  const TerrainSettings& settings) {
    const TerrainColumns columns = generate_columns(image, layout, settings);
    return generate_voxel_volume(columns, settings);
}


VoxelVolume generate_voxel_volume(
    const WorldDataMapImages& maps, const TerrainSettings& settings) {
    validate_volume_settings(settings);
    const std::size_t width = maps.elevation.width;
    const std::size_t depth = maps.elevation.height;
    if (width == 0 || depth == 0 ||
        width > std::numeric_limits<std::size_t>::max() / depth) {
        throw std::invalid_argument("world data maps have invalid dimensions");
    }
    const std::size_t count = width * depth;
    const auto validate_map = [&](const auto& map, const char* name) {
        if (map.width != width || map.height != depth ||
            map.pixels.size() != count) {
            throw std::invalid_argument(
                std::string("world data map dimensions mismatch: ") + name);
        }
    };
    validate_map(maps.elevation, "elevation");
    validate_map(maps.material_id, "material_id");
    validate_map(maps.biome_id, "biome_id");
    validate_map(maps.feature_flags, "feature_flags");
    validate_map(maps.ocean_mask, "ocean_mask");
    validate_map(maps.mountain_strength, "mountain_strength");
    validate_map(maps.lake_bed_elevation, "lake_bed_elevation");
    validate_map(maps.lake_mask, "lake_mask");
    validate_map(maps.river_strength, "river_strength");
    validate_map(maps.river_influence, "river_influence");
    validate_map(maps.stream_order, "stream_order");

    const double height_span =
        static_cast<double>(settings.max_height) - settings.min_height;
    const auto decode_height = [&](std::uint16_t sample) {
        const double normalized = static_cast<double>(sample) / 65535.0;
        const double world_height =
            static_cast<double>(settings.min_height) + normalized * height_span;
        return static_cast<std::uint32_t>(
            std::clamp(std::floor(world_height + 0.5), 0.0,
                       static_cast<double>(settings.volume_height - 1u)));
    };

    TerrainColumns columns;
    columns.width = width;
    columns.depth = depth;
    columns.columns.reserve(count);
    const auto continuous_height = [&](std::size_t index) {
        const double normalized =
            static_cast<double>(maps.elevation.pixels[index]) / 65535.0;
        return static_cast<double>(settings.min_height) +
               normalized * height_span;
    };
    const auto local_slope = [&](std::size_t x, std::size_t z) {
        const double center = continuous_height(z * width + x);
        double maximum_delta = 0.0;
        constexpr std::array<std::array<int, 2>, 4> neighbors{{
            {{-1, 0}}, {{1, 0}}, {{0, -1}}, {{0, 1}},
        }};
        for (const auto& offset : neighbors) {
            const auto nx = static_cast<std::int64_t>(x) + offset[0];
            const auto nz = static_cast<std::int64_t>(z) + offset[1];
            if (nx < 0 || nz < 0 ||
                nx >= static_cast<std::int64_t>(width) ||
                nz >= static_cast<std::int64_t>(depth)) {
                continue;
            }
            const double neighbor = continuous_height(
                static_cast<std::size_t>(nz) * width +
                static_cast<std::size_t>(nx));
            maximum_delta = std::max(maximum_delta,
                                     std::abs(neighbor - center));
        }
        return maximum_delta;
    };
    for (std::size_t z = 0; z < depth; ++z) {
        for (std::size_t x = 0; x < width; ++x) {
            const std::size_t index = z * width + x;
            std::uint8_t material = maps.material_id.pixels[index];
            const std::uint8_t biome = maps.biome_id.pixels[index];
            // The biome ID is semantic data, not a display color. Give
            // characteristic ecosystems a stable surface material even
            // when the biome's generic material is a broad fallback.
            switch (biome) {
                case 12u: material = 4u; break;  // hot desert: sand
                case 14u: case 24u: material = 8u; break; // tundra / snow
                case 17u: case 25u: material = 3u; break; // alpine rock
                case 18u: case 27u: material = 15u; break; // wetlands / salt marsh
                case 19u: material = 11u; break; // mangrove mud
                case 22u: material = 6u; break;  // cold steppe gravel
                case 23u: material = 13u; break; // badlands
                default: break;
            }
            const double mountain =
                static_cast<double>(maps.mountain_strength.pixels[index]) /
                65535.0;
            const double slope = local_slope(x, z);

            // The sampler already creates mountain massifs and ridge relief
            // in elevation. Here the mountain field controls the exposed
            // surface: cold alpine peaks become snow, steep ridges bare rock,
            // and shoulders retain the biome's ordinary ground cover.
            if (mountain >= 0.58) {
                // Reuses the column's biome ID from above; no second
                // declaration, so the outer name is not shadowed.
                if ((biome == 14u || biome == 24u) &&
                    continuous_height(index) >=
                        static_cast<double>(settings.min_height) +
                        0.62 * (static_cast<double>(settings.max_height) -
                                settings.min_height)) {
                    material = 8u;  // snow on high tundra/alpine peaks
                } else if (slope >= 1.5) {
                    material = 14u; // basalt on steep exposed faces
                } else {
                    material = 3u;  // stone on high rocky terrain
                }
            } else if (mountain >= 0.32 && slope >= 1.0) {
                material = 3u;      // rocky lower mountain shoulders
            } else if (maps.biome_id.pixels[index] == 17u ||
                       maps.biome_id.pixels[index] == 25u) {
                material = 3u;      // alpine rock / rocky plateau
            }

            const bool ocean = maps.ocean_mask.pixels[index] != 0u;
            const bool lake = maps.lake_mask.pixels[index] != 0u;
            const double river_strength =
                static_cast<double>(maps.river_strength.pixels[index]) / 65535.0;
            std::uint8_t stream_order = maps.stream_order.pixels[index];
            const double river_influence =
                static_cast<double>(maps.river_influence.pixels[index]) /
                65535.0;
            const bool river = !ocean && !lake &&
                (stream_order > 0u || river_influence >= 0.80) &&
                (river_strength > 0.0 || river_influence >= 0.80);
            if (river && stream_order == 0u) stream_order = 1u;
            const std::uint32_t surface_height =
                decode_height(maps.elevation.pixels[index]);
            std::uint32_t bed_height = surface_height;
            std::uint32_t water_surface_height = 0u;
            bool has_inland_water = false;

            if (lake) {
                bed_height = decode_height(
                    maps.lake_bed_elevation.pixels[index]);
                water_surface_height = surface_height;
                has_inland_water = water_surface_height > bed_height;
                material = 7u; // clay lake bed
            } else if (river) {
                const std::uint32_t incision =
                    stream_order >= 5u ? 3u :
                    stream_order >= 3u ? 2u : 1u;
                bed_height = surface_height > incision
                    ? surface_height - incision : 0u;
                water_surface_height = surface_height;
                has_inland_water = water_surface_height > bed_height;
                material = stream_order >= 3u ? 6u : 4u; // gravel / sand
            }

            columns.columns.push_back(VoxelColumn{
                x, z, bed_height, material,
                maps.biome_id.pixels[index],
                ocean ? std::uint8_t{255} : std::uint8_t{0},
                settings.solid_density,
                maps.feature_flags.pixels[index],
                water_surface_height,
                has_inland_water,
            });
        }
    }
    return generate_voxel_volume(columns, settings);
}

}  // namespace ws::rgba_terrain_core
