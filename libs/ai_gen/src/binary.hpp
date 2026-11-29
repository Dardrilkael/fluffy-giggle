#pragma once

#include "model_impl.hpp"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <vector>

namespace ws::ai_gen::detail {

static_assert(sizeof(float) == sizeof(std::uint32_t) &&
                  std::numeric_limits<float>::is_iec559,
              "ai_gen files require IEEE-754 binary32 floats");

class BinaryWriter {
public:
    std::vector<std::uint8_t> bytes;

    void write_u32(std::uint32_t value) {
        for (unsigned int i = 0; i < 4; ++i) {
            bytes.push_back(static_cast<std::uint8_t>(value >> (i * 8U)));
        }
    }
    void write_u64(std::uint64_t value) {
        for (unsigned int i = 0; i < 8; ++i) {
            bytes.push_back(static_cast<std::uint8_t>(value >> (i * 8U)));
        }
    }
    void write_size(std::size_t value) {
        write_u64(static_cast<std::uint64_t>(value));
    }
    void write_float(float value) {
        write_u32(std::bit_cast<std::uint32_t>(value));
    }
    void write_bytes(std::span<const std::uint8_t> values) {
        bytes.insert(bytes.end(), values.begin(), values.end());
    }
    void write_string(std::string_view value) {
        write_u64(static_cast<std::uint64_t>(value.size()));
        const auto* first = reinterpret_cast<const std::uint8_t*>(value.data());
        write_bytes(std::span<const std::uint8_t>(first, value.size()));
    }
};

class BinaryReader {
public:
    explicit BinaryReader(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}

    std::size_t position = 0;

    [[nodiscard]] std::size_t remaining() const noexcept {
        return position <= bytes_.size() ? bytes_.size() - position : 0;
    }
    [[nodiscard]] bool read_u32(std::uint32_t& value) noexcept {
        if (remaining() < 4) return false;
        value = 0;
        for (unsigned int i = 0; i < 4; ++i) {
            value |= static_cast<std::uint32_t>(bytes_[position + i]) << (i * 8U);
        }
        position += 4;
        return true;
    }
    [[nodiscard]] bool read_u64(std::uint64_t& value) noexcept {
        if (remaining() < 8) return false;
        value = 0;
        for (unsigned int i = 0; i < 8; ++i) {
            value |= static_cast<std::uint64_t>(bytes_[position + i]) << (i * 8U);
        }
        position += 8;
        return true;
    }
    [[nodiscard]] bool read_size(std::size_t& value) noexcept {
        std::uint64_t encoded = 0;
        if (!read_u64(encoded) ||
            encoded > std::numeric_limits<std::size_t>::max()) {
            return false;
        }
        value = static_cast<std::size_t>(encoded);
        return true;
    }
    [[nodiscard]] bool read_float(float& value) noexcept {
        std::uint32_t bits = 0;
        if (!read_u32(bits)) return false;
        value = std::bit_cast<float>(bits);
        return true;
    }
    [[nodiscard]] bool read_bytes(std::span<std::uint8_t> values) noexcept {
        if (remaining() < values.size()) return false;
        std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(position),
                    values.size(), values.begin());
        position += values.size();
        return true;
    }
    [[nodiscard]] bool read_string(std::string& value,
                                   std::size_t maximum_size) {
        std::size_t size = 0;
        if (!read_size(size) || size > maximum_size || remaining() < size) {
            return false;
        }
        const auto* first = reinterpret_cast<const char*>(bytes_.data() + position);
        value.assign(first, size);
        position += size;
        return true;
    }

private:
    std::span<const std::uint8_t> bytes_;
};

}  // namespace ws::ai_gen::detail
