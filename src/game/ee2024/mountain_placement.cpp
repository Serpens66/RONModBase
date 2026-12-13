#include "game/ee2024/mountain_placement.hpp"
#include "core/platform.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

namespace rf::mountain_placement {
namespace {
constexpr char feature[] = "fast_mountain_placement";
constexpr int max_map_edge = 495;
constexpr std::uintptr_t exclusion_finish = 0x498858;
std::uintptr_t game_image{};

template<class T> T read(std::uintptr_t address, std::size_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address + offset), sizeof(value));
    return value;
}

struct Coordinates {
    std::uintptr_t x{}, y{};
    int count{};
};

bool coordinates(std::uintptr_t x, std::uintptr_t y, Coordinates& result) noexcept {
    const auto count = read<int>(x, 4);
    if (count < 0 || count > max_map_edge * max_map_edge || read<int>(y, 4) != count ||
        read<int>(x, 8) < count || read<int>(y, 8) < count) return false;
    result = {read<std::uintptr_t>(x, 0x10), read<std::uintptr_t>(y, 0x10), count};
    return !count || (result.x && result.y);
}

int distance(int dx, int dy) noexcept {
    const auto [low, high] = std::minmax(dx, dy);
    return high ? high + low * low / (2 * high) : 0;
}

void placement_hook(safetyhook::Context& context) noexcept {
    check(context, read<std::uintptr_t>(game_image, 0x806188), game_image + exclusion_finish);
}

HookRequest guard(std::uintptr_t base, const char* name, std::uint32_t rva, std::size_t size,
                  const char* original_hash, std::span<const std::uint16_t> relocations = {}) {
    std::vector<std::uint8_t> live(size);
    SIZE_T copied{};
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(base + rva),
                           live.data(), live.size(), &copied) || copied != live.size())
        throw std::runtime_error(std::string("Cannot read ") + name);

    auto normalized = live;
    const auto delta = base - 0x400000;
    for (const auto offset : relocations) {
        auto value = read<std::uint32_t>(reinterpret_cast<std::uintptr_t>(normalized.data()), offset) - delta;
        std::memcpy(normalized.data() + offset, &value, sizeof(value));
    }
    if (sha256(normalized) != original_hash)
        throw std::runtime_error(std::string("Native bytes differ for ") + name);
    return {name, rva, std::move(live), HookKind::guard, nullptr, nullptr, feature, "ronmodbase"};
}
}

void check(safetyhook::Context& context, std::uintptr_t world, std::uintptr_t quick_check) noexcept {
    if (!world) return;
    const auto width = read<int>(world, 0x18);
    const auto height = read<int>(world, 0x1c);
    const auto center_x = read<int>(context.ebp, 0x0c);
    const auto center_y = read<int>(context.ebp, 0x10);
    if (width > max_map_edge || height > max_map_edge ||
        center_x < 0 || center_x >= width || center_y < 0 || center_y >= height) return;

    const auto start_x_array = read<std::uintptr_t>(context.ebp, 0x18);
    const auto start_y_array = read<std::uintptr_t>(context.ebp, 0x1c);
    if (start_x_array != world + 0x80 || start_y_array != world + 0x9c) return;
    Coordinates starts;
    if (!coordinates(start_x_array, start_y_array, starts)) return;

    if (starts.count) {
        const auto vtable = read<std::uintptr_t>(context.esi, 4);
        const auto range_data = context.esi + read<int>(vtable, 0x0c);
        Coordinates offsets;
        if (!coordinates(range_data + 0x40, range_data + 0x5c, offsets)) return;
        std::int64_t radius{};
        for (int i = 0; i < offsets.count; ++i) {
            const auto x = read<int>(offsets.x, i * sizeof(int));
            const auto y = read<int>(offsets.y, i * sizeof(int));
            radius = std::max(radius, std::abs(std::int64_t{x}) + std::abs(std::int64_t{y}));
        }

        // This is the z38 margin. The coordinate bounds keep all native distances in the audited branch.
        const auto minimum = std::max(0, read<int>(context.ebp, 0x14));
        const auto threshold = (minimum + radius) * 11 / 10 + 2;
        for (int i = 0; i < starts.count; ++i) {
            const auto x = read<int>(starts.x, i * sizeof(int));
            const auto y = read<int>(starts.y, i * sizeof(int));
            if (x < 0 || x >= width || y < 0 || y >= height ||
                distance(std::abs(center_x - x), std::abs(center_y - y)) < threshold) return;
        }
    }
    // Nothing has been inserted into the scratch list. Native terrain verification and unwind still run.
    context.eip = quick_check;
}

std::vector<HookRequest> plans(std::uintptr_t base) {
    constexpr std::array<std::uint16_t, 25> exclusion_relocations{
        0x18, 0x4b, 0x64, 0x98, 0xa8, 0xae, 0xb7, 0xbc, 0xc2, 0xca, 0xcf, 0xdd, 0x137,
        0x14d, 0x166, 0x16c, 0x17b, 0x189, 0x1a2, 0x1aa, 0x1b2, 0x1c7, 0x1d1, 0x1e0, 0x1f3,
    };
    std::vector<HookRequest> result{
        {"mountain_exclusion_prefilter", 0x498655, {0x33, 0xc0, 0x89, 0x45, 0xec},
         HookKind::mid_hook, reinterpret_cast<void*>(placement_hook), nullptr, feature, "ronmodbase"},
        guard(base, "mountain_exclusion_loop", 0x49865a, exclusion_finish - 0x49865a,
              "390fd4cd82393159b41e92df333a4c837d75ab846a0ef7acc3103fec0ca44d76", exclusion_relocations),
        guard(base, "mountain_exclusion_distance", 0x6cff0, 0x69,
              "bcf53fd12b21444637bf5edf05671aa71d10185440d963b8cba8fd89646b0c0c"),
    };
    game_image = base;
    return result;
}
}
