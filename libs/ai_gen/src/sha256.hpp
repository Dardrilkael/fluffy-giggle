#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace ws::ai_gen::detail {

class Sha256 {
public:
    Sha256();
    void update(std::span<const std::uint8_t> bytes) noexcept;
    [[nodiscard]] std::array<std::uint8_t, 32> finish();

private:
    void transform(const std::uint8_t* block) noexcept;

    std::array<std::uint32_t, 8> state_{};
    std::array<std::uint8_t, 64> buffer_{};
    std::size_t buffered_ = 0;
    std::uint64_t total_bytes_ = 0;
};

[[nodiscard]] std::array<std::uint8_t, 32> sha256(
    std::span<const std::uint8_t> bytes);

}  // namespace ws::ai_gen::detail
