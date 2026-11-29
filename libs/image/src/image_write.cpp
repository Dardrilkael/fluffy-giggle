#include <ws/image/image.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#if defined(_MSC_VER)
#pragma warning(push, 0)
#elif defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#endif
#include <stb_image_write.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__clang__)
#pragma clang diagnostic pop
#endif

namespace ws::image {
namespace {

[[nodiscard]] ws::core::unexpected<ws::core::Error> encode_error(
    ErrorCode code, std::string message) {
    return ws::core::fail(static_cast<std::int32_t>(code), "image",
                          std::move(message));
}

}  // namespace

namespace {

[[nodiscard]] std::uint32_t png_crc32(
    std::span<const std::uint8_t> bytes) noexcept {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (const std::uint8_t byte : bytes) {
        crc ^= byte;
        for (unsigned bit = 0; bit < 8; ++bit) {
            const std::uint32_t mask = 0u - (crc & 1u);
            crc = (crc >> 1u) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

void append_be32(std::vector<std::uint8_t>& output, std::uint32_t value) {
    output.push_back(static_cast<std::uint8_t>(value >> 24u));
    output.push_back(static_cast<std::uint8_t>(value >> 16u));
    output.push_back(static_cast<std::uint8_t>(value >> 8u));
    output.push_back(static_cast<std::uint8_t>(value));
}

void append_png_chunk(std::vector<std::uint8_t>& output,
                      const std::array<std::uint8_t, 4>& type,
                      std::span<const std::uint8_t> data) {
    if (data.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw std::length_error("PNG chunk exceeds the 32-bit PNG length limit");
    }
    append_be32(output, static_cast<std::uint32_t>(data.size()));
    const std::size_t crc_start = output.size();
    output.insert(output.end(), type.begin(), type.end());
    output.insert(output.end(), data.begin(), data.end());
    const auto crc = png_crc32(std::span<const std::uint8_t>(
        output.data() + crc_start, output.size() - crc_start));
    append_be32(output, crc);
}

[[nodiscard]] ws::core::Status write_png_bytes(
    std::string_view path, std::span<const std::uint8_t> png) {
    const std::string filename(path);
    std::ofstream file(filename, std::ios::binary | std::ios::trunc);
    if (!file) {
        return encode_error(ErrorCode::encode_failed,
                            "could not open PNG output file");
    }
    file.write(reinterpret_cast<const char*>(png.data()),
               static_cast<std::streamsize>(png.size()));
    file.flush();
    if (!file) {
        return encode_error(ErrorCode::encode_failed,
                            "could not finish writing PNG output file");
    }
    return {};
}

[[nodiscard]] std::vector<std::uint8_t> make_gray16_png(
    std::uint32_t width, std::uint32_t height,
    std::span<const std::uint16_t> pixels) {
    const std::size_t row_bytes = static_cast<std::size_t>(width) * 2u;
    const std::size_t filtered_row_bytes = row_bytes + 1u;
    if (filtered_row_bytes > std::numeric_limits<std::size_t>::max() / height) {
        throw std::length_error("grayscale16 PNG scanline size overflows size_t");
    }

    // PNG filter type 0 followed by big-endian 16-bit grayscale samples.
    std::vector<std::uint8_t> raw(filtered_row_bytes * height);
    for (std::size_t y = 0; y < height; ++y) {
        const std::size_t row = y * filtered_row_bytes;
        raw[row] = 0;
        for (std::size_t x = 0; x < width; ++x) {
            const std::uint16_t value = pixels[y * width + x];
            raw[row + 1u + x * 2u] = static_cast<std::uint8_t>(value >> 8u);
            raw[row + 2u + x * 2u] = static_cast<std::uint8_t>(value);
        }
    }

    // A standards-compliant zlib stream using DEFLATE stored blocks. This
    // avoids adding another runtime dependency and is deterministic; PNG
    // compression is not the responsibility of the terrain data format.
    std::vector<std::uint8_t> zlib;
    zlib.reserve(raw.size() + raw.size() / 65535u * 5u + 16u);
    zlib.push_back(0x78u);
    zlib.push_back(0x01u);
    std::size_t offset = 0;
    while (offset < raw.size()) {
        const std::size_t block_size =
            std::min<std::size_t>(65535u, raw.size() - offset);
        const bool final_block = offset + block_size == raw.size();
        zlib.push_back(final_block ? 0x01u : 0x00u);
        const auto length = static_cast<std::uint16_t>(block_size);
        const auto inverse = static_cast<std::uint16_t>(~length);
        zlib.push_back(static_cast<std::uint8_t>(length));
        zlib.push_back(static_cast<std::uint8_t>(length >> 8u));
        zlib.push_back(static_cast<std::uint8_t>(inverse));
        zlib.push_back(static_cast<std::uint8_t>(inverse >> 8u));
        zlib.insert(zlib.end(), raw.begin() + static_cast<std::ptrdiff_t>(offset),
                    raw.begin() + static_cast<std::ptrdiff_t>(offset + block_size));
        offset += block_size;
    }

    std::uint32_t a = 1u;
    std::uint32_t b = 0u;
    for (const std::uint8_t value : raw) {
        a = (a + value) % 65521u;
        b = (b + a) % 65521u;
    }
    append_be32(zlib, (b << 16u) | a);

    std::vector<std::uint8_t> png{
        0x89u, 0x50u, 0x4Eu, 0x47u, 0x0Du, 0x0Au, 0x1Au, 0x0Au};
    std::vector<std::uint8_t> ihdr;
    ihdr.reserve(13u);
    append_be32(ihdr, width);
    append_be32(ihdr, height);
    ihdr.insert(ihdr.end(), {16u, 0u, 0u, 0u, 0u}); // gray16, deflate, filter, no interlace
    append_png_chunk(png, {'I', 'H', 'D', 'R'}, ihdr);
    append_png_chunk(png, {'I', 'D', 'A', 'T'}, zlib);
    append_png_chunk(png, {'I', 'E', 'N', 'D'}, {});
    return png;
}

}  // namespace

ws::core::Status write_rgba8_png_file(
    std::string_view path, std::uint32_t width, std::uint32_t height,
    std::span<const std::uint8_t> pixels) {
    if (path.empty()) {
        return encode_error(ErrorCode::invalid_argument,
                            "PNG output path is empty");
    }
    if (width == 0 || height == 0 ||
        width > static_cast<std::uint32_t>(
                    std::numeric_limits<int>::max() / 4) ||
        height > static_cast<std::uint32_t>(
                     std::numeric_limits<int>::max())) {
        return encode_error(ErrorCode::invalid_dimensions,
                            "PNG dimensions are zero or exceed encoder limits");
    }

    const std::size_t w = width;
    const std::size_t h = height;
    if (w > std::numeric_limits<std::size_t>::max() / h ||
        w * h > std::numeric_limits<std::size_t>::max() / 4u) {
        return encode_error(ErrorCode::invalid_dimensions,
                            "RGBA PNG byte count overflows size_t");
    }
    const std::size_t expected = w * h * 4u;
    if (pixels.size() != expected) {
        return encode_error(ErrorCode::invalid_argument,
                            "RGBA PNG byte count does not match dimensions");
    }

    const std::string null_terminated_path(path);
    const int stride = static_cast<int>(width * 4u);
    if (stbi_write_png(null_terminated_path.c_str(),
                       static_cast<int>(width), static_cast<int>(height),
                       4, pixels.data(), stride) == 0) {
        return encode_error(ErrorCode::encode_failed,
                            "stb_image_write could not encode PNG file");
    }
    return {};
}


bool Gray8Image::valid() const noexcept {
    const auto w = static_cast<std::size_t>(width);
    const auto h = static_cast<std::size_t>(height);
    return width != 0 && height != 0 &&
           w <= std::numeric_limits<std::size_t>::max() / h &&
           pixels.size() == w * h;
}

bool Gray16Image::valid() const noexcept {
    const auto w = static_cast<std::size_t>(width);
    const auto h = static_cast<std::size_t>(height);
    return width != 0 && height != 0 &&
           w <= std::numeric_limits<std::size_t>::max() / h &&
           pixels.size() == w * h;
}

ws::core::Status write_gray8_png_file(
    std::string_view path, std::uint32_t width, std::uint32_t height,
    std::span<const std::uint8_t> pixels) {
    if (path.empty()) {
        return encode_error(ErrorCode::invalid_argument, "PNG output path is empty");
    }
    if (width == 0 || height == 0 ||
        width > static_cast<std::uint32_t>(std::numeric_limits<int>::max()) ||
        height > static_cast<std::uint32_t>(std::numeric_limits<int>::max())) {
        return encode_error(ErrorCode::invalid_dimensions,
                            "PNG dimensions are zero or exceed encoder limits");
    }
    const std::size_t w = width;
    const std::size_t h = height;
    if (w > std::numeric_limits<std::size_t>::max() / h || pixels.size() != w * h) {
        return encode_error(ErrorCode::invalid_argument,
                            "grayscale8 PNG byte count does not match dimensions");
    }
    const std::string filename(path);
    if (stbi_write_png(filename.c_str(), static_cast<int>(width),
                       static_cast<int>(height), 1, pixels.data(),
                       static_cast<int>(width)) == 0) {
        return encode_error(ErrorCode::encode_failed,
                            "stb_image_write could not encode grayscale8 PNG");
    }
    return {};
}

ws::core::Status write_gray16_png_file(
    std::string_view path, std::uint32_t width, std::uint32_t height,
    std::span<const std::uint16_t> pixels) {
    if (path.empty()) {
        return encode_error(ErrorCode::invalid_argument, "PNG output path is empty");
    }
    if (width == 0 || height == 0 ||
        width > static_cast<std::uint32_t>(std::numeric_limits<int>::max() / 2) ||
        height > static_cast<std::uint32_t>(std::numeric_limits<int>::max())) {
        return encode_error(ErrorCode::invalid_dimensions,
                            "PNG dimensions are zero or exceed encoder limits");
    }
    const std::size_t w = width;
    const std::size_t h = height;
    if (w > std::numeric_limits<std::size_t>::max() / h ||
        pixels.size() != w * h ||
        w > (std::numeric_limits<std::size_t>::max() - 1u) / 2u) {
        return encode_error(ErrorCode::invalid_argument,
                            "grayscale16 PNG sample count does not match dimensions");
    }
    try {
        const auto png = make_gray16_png(width, height, pixels);
        return write_png_bytes(path, png);
    } catch (const std::exception& exception) {
        return encode_error(ErrorCode::encode_failed, exception.what());
    }
}
}  // namespace ws::image
