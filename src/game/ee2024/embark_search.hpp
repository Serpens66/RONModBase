#pragma once

#include "game/ee2024/object_lifetimes.hpp"
#include <RoNFixes/simulation.h>

#include <array>
#include <bit>
#include <cstring>

namespace rf::embark_search {

inline constexpr std::uint32_t max_radius_cells = 8;
inline constexpr std::uint32_t max_retry_frames = 32;
inline constexpr std::int32_t coord_per_path_cell = 192;
// '@' cannot occur in a plugin id, so this save record has no plugin owner.
inline constexpr char retry_state_id[] = "@embark_retry";

namespace detail {

constexpr std::uintptr_t game_slot = 0x8061ec;
constexpr std::size_t game_frame = 0x550;
constexpr std::uint32_t failure_rva = 0x1ece9d;
constexpr std::size_t argument_bytes = 16 * sizeof(std::uint32_t);

template<class T>
T read(std::uintptr_t address) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

struct Attempt {
    std::uint64_t generation{};
    std::uint32_t key{};
    std::int32_t frame{};
};

static_assert(sizeof(Attempt) == 16 && std::endian::native == std::endian::little);
using RetryTable = std::array<Attempt, 4096>;
static_assert(sizeof(RetryTable) == 65536);

constexpr std::uint32_t slot_count = 32768;
constexpr std::uint32_t owner_count = 10;

constexpr std::size_t bucket(std::uint32_t key) noexcept {
    // Use stable owner/slot bits. Adjacent slots distribute across the full table.
    return (key * 0x9e3779b9u) >> 20;
}

struct Search {
    std::uintptr_t image{};
    std::int32_t minimum_radius{};
    std::int32_t retry_frames{};
    std::uint64_t revision{};
    RetryTable failed{};

    void synchronize() noexcept {
        const auto current = object_lifetimes::live_state().revision();
        if (revision == current) return;
        failed.fill({});
        revision = current;
    }

    Attempt attempt(std::uintptr_t unit) const noexcept {
        if (!retry_frames || !unit) return {};
        const auto game = read<std::uintptr_t>(image + game_slot);
        if (!game) return {};
        const auto frame = read<std::int32_t>(game + game_frame);
        const auto owner = read<std::uint8_t>(unit + 9);
        const auto slot = read<std::int16_t>(unit + 0x0a);
        const auto uid = read<std::uint16_t>(unit + 0x30);
        const auto generation = object_lifetimes::live_state().generation(owner, slot, uid);
        if (!generation || frame < 0) return {};
        return {generation, owner * slot_count + static_cast<std::uint32_t>(slot), frame};
    }
};

inline Search search;

inline bool same_object(const Attempt& a, const Attempt& b) noexcept {
    return a.generation == b.generation && a.key == b.key;
}

inline void before_call(safetyhook::Context& context) noexcept {
    const auto attempt = search.attempt(context.esi);
    if (attempt.generation) {
        search.synchronize();
        const auto& last = search.failed[bucket(attempt.key)];
        if (same_object(last, attempt) && attempt.frame >= last.frame &&
            attempt.frame - last.frame < search.retry_frames) {
            // The skipped thiscall would pop all 16 arguments. The mid-hook
            // backend pops the continuation from the final dead argument slot.
            const auto failure = search.image + failure_rva;
            context.eax = 1;
            context.trampoline_esp = context.esp + argument_bytes - sizeof(failure);
            std::memcpy(reinterpret_cast<void*>(context.trampoline_esp), &failure, sizeof(failure));
            return;
        }
    }

    // Before the CALL, argument six is at ESP+20 with no return address yet.
    const auto radius = context.esp + 20;
    if (search.minimum_radius && read<std::int32_t>(radius) < search.minimum_radius)
        std::memcpy(reinterpret_cast<void*>(radius), &search.minimum_radius, sizeof(search.minimum_radius));
}

inline void after_call(safetyhook::Context& context) noexcept {
    const auto attempt = search.attempt(context.esi);
    if (!attempt.generation) return;
    search.synchronize();
    auto& last = search.failed[bucket(attempt.key)];
    if (context.eax)
        last = attempt;
    else if (same_object(last, attempt))
        last = {};
}

inline std::uint32_t __stdcall write_retries(std::uint8_t* data, std::uint32_t length) noexcept {
    if (length != sizeof(RetryTable)) return 0;
    search.synchronize();
    std::memcpy(data, search.failed.data(), length);
    return 1;
}

inline std::uint32_t __stdcall validate_retries(const std::uint8_t* data, std::uint32_t length) noexcept {
    if (length != sizeof(RetryTable)) return 0;
    for (std::size_t i = 0; i < search.failed.size(); ++i) {
        Attempt entry{};
        std::memcpy(&entry, data + i * sizeof(entry), sizeof(entry));
        if (entry.generation ? entry.frame < 0 || entry.key >= owner_count * slot_count || bucket(entry.key) != i
                             : entry.key != 0 || entry.frame != 0)
            return 0;
    }
    return 1;
}

inline void __stdcall restore_retries(const std::uint8_t* data, std::uint32_t length) noexcept {
    search.revision = object_lifetimes::live_state().revision();
    if (length == sizeof(RetryTable))
        std::memcpy(search.failed.data(), data, length);
    else
        search.failed.fill({});
}

}

inline constexpr RONModBaseSimulationStateV1 retry_state{
    sizeof(RONModBaseSimulationStateV1), 1, sizeof(detail::RetryTable),
    detail::write_retries, detail::validate_retries, detail::restore_retries,
};

inline void configure(std::uintptr_t image, std::uint32_t cells, std::uint32_t retry_frames) noexcept {
    detail::search.image = image;
    detail::search.minimum_radius = static_cast<std::int32_t>(cells) * coord_per_path_cell;
    detail::search.retry_frames = static_cast<std::int32_t>(retry_frames);
    detail::restore_retries(nullptr, 0);
}

inline std::array<HookRequest, 3> plans() {
    constexpr auto feature = "embark_search";
    return {{
        {"embark_native_radius_argument", 0x1eccbb, {0xff, 0xb7, 0x98, 0, 0, 0}, HookKind::guard,
         nullptr, nullptr, feature, "ronmodbase"},
        {"embark_nearby_spot_call", 0x1ecccd, {0xe8, 0x9e, 0x11, 0x03, 0}, HookKind::mid_hook,
         reinterpret_cast<void*>(detail::before_call), nullptr, feature, "ronmodbase"},
        {"embark_native_search_result", 0x1eccd2, {0x85, 0xc0, 0x74, 0x08, 0xe9, 0xc2, 0x01, 0, 0}, HookKind::mid_hook,
         reinterpret_cast<void*>(detail::after_call), nullptr, feature, "ronmodbase"},
    }};
}

}
