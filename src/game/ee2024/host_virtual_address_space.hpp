#pragma once

#include <RoNFixes/virtual_address_space.h>
#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace rf::host_virtual_address_space {

inline constexpr std::uint8_t kind = 4;
inline constexpr std::uint8_t version = 1;
inline constexpr std::size_t sample_size = 5;

struct Sample {
    std::uint8_t status{RONMODBASE_HOST_VIRTUAL_ADDRESS_SPACE_WAITING};
    std::uint32_t occupied_mib{};
    bool operator==(const Sample&) const noexcept = default;
};

constexpr Sample observation(bool success, std::uint64_t total, std::uint64_t available) noexcept {
    if (!success || !total || available > total || ((total - available) >> 20) > UINT32_MAX)
        return {RONMODBASE_HOST_VIRTUAL_ADDRESS_SPACE_MEASUREMENT_FAILED, 0};
    return {RONMODBASE_HOST_VIRTUAL_ADDRESS_SPACE_MEASURED,
            static_cast<std::uint32_t>((total - available) >> 20)};
}

constexpr std::array<std::uint8_t, sample_size> encode(Sample sample) noexcept {
    return {sample.status, static_cast<std::uint8_t>(sample.occupied_mib),
            static_cast<std::uint8_t>(sample.occupied_mib >> 8), static_cast<std::uint8_t>(sample.occupied_mib >> 16),
            static_cast<std::uint8_t>(sample.occupied_mib >> 24)};
}

constexpr std::optional<Sample> decode(std::span<const std::uint8_t> bytes, bool checkpoint = false) noexcept {
    if (bytes.size() != sample_size) return {};
    const auto occupied = static_cast<std::uint32_t>(bytes[1]) | (static_cast<std::uint32_t>(bytes[2]) << 8) |
        (static_cast<std::uint32_t>(bytes[3]) << 16) | (static_cast<std::uint32_t>(bytes[4]) << 24);
    const auto status = bytes[0];
    if (status == RONMODBASE_HOST_VIRTUAL_ADDRESS_SPACE_MEASURED ||
        (!occupied && (status == RONMODBASE_HOST_VIRTUAL_ADDRESS_SPACE_MEASUREMENT_FAILED ||
                      (checkpoint && status == RONMODBASE_HOST_VIRTUAL_ADDRESS_SPACE_WAITING))))
        return Sample{status, occupied};
    return {};
}

class State {
    Sample applied_{};
    std::optional<Sample> latest_;
    std::optional<std::uint32_t> last_tick_;
    bool awaiting_echo_{};
public:
    Sample applied() const noexcept { return applied_; }
    bool due(std::uint32_t tick) const noexcept {
        return !last_tick_ || tick < *last_tick_ || tick - *last_tick_ >= 150;
    }
    void observe(std::uint32_t tick, Sample sample) noexcept {
        latest_ = sample;
        last_tick_ = tick;
    }
    std::optional<Sample> pending() const noexcept {
        return !awaiting_echo_ && latest_ && *latest_ != applied_ ? latest_ : std::nullopt;
    }
    void sent() noexcept { awaiting_echo_ = true; }
    void apply(Sample sample) noexcept {
        applied_ = sample;
        awaiting_echo_ = false;
    }
    void clear_publisher() noexcept {
        latest_.reset();
        last_tick_.reset();
        awaiting_echo_ = false;
    }
    void restore(Sample sample) noexcept {
        clear_publisher();
        applied_ = sample;
    }
};

}
