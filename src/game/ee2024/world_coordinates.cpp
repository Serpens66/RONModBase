#include "game/ee2024/world_coordinates.hpp"

#include "core/platform.hpp"

#include <RoNFixes/world_coordinates.h>
#include <algorithm>
#include <cstring>

namespace rf::world_coordinates {
namespace {
constexpr std::uintptr_t rules_rva = 0xa7fca8;
constexpr std::uintptr_t original_table_rva = 0x8ab3ac;
constexpr std::uintptr_t centered_table_rva = 0x8ae5fc;
constexpr std::uintptr_t alloc_import_rva = 0x6c54f0;
constexpr std::uintptr_t free_import_rva = 0x6c5500;
constexpr std::uintptr_t rules_resume_rva = 0x18f34f;
constexpr std::uintptr_t rules_error_rva = 0x18fd0e;
constexpr unsigned rule_scale = 4 * 24;
std::uintptr_t image;
unsigned minimum;

template <class T>
T read(std::uintptr_t address) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

bool replace_table(unsigned entries) noexcept {
    if (live_capacity(image) == entries) return true;

    using Allocate = void* (__cdecl *)(std::size_t);
    using Release = void (__cdecl *)(void*);
    const auto allocate = read<Allocate>(image + alloc_import_rva);
    const auto release = read<Release>(image + free_import_rva);
    auto*& original = *reinterpret_cast<std::int32_t**>(image + original_table_rva);
    auto*& centered = *reinterpret_cast<std::int32_t**>(image + centered_table_rva);
    if (!allocate || !release) return false;

    auto* replacement = static_cast<std::int32_t*>(allocate(2 * entries * sizeof(std::int32_t)));
    if (!replacement) return false;
    auto* center = replacement + entries;
    const auto end = static_cast<int>(entries);
    for (int i = -end; i < end; ++i) center[i] = (i < 0 ? i - 2 : i) / 3;

    // Rules loading is serialized with the table consumers. Publish both
    // pointers only after the new game-heap allocation is fully initialized.
    auto* prior = original;
    original = replacement;
    centered = center;
    if (prior) release(prior);
    return true;
}

void rebuild_for_rules(safetyhook::Context& context) noexcept {
    const auto rules = read<std::uintptr_t>(image + rules_rva);
    const auto giant = rules ? read<int>(rules + 0x24c) : 0;
    if (giant > 0 && static_cast<unsigned>(giant) <= RONMODBASE_WORLD_COORDINATE_CAPACITY_MAX / rule_scale) {
        const auto entries = std::max(static_cast<unsigned>(giant) * rule_scale, minimum);
        if (replace_table(entries)) {
            context.eip = image + rules_resume_rva;
            return;
        }
        try { runtime_event("Rules coordinate table: allocation failed, retained previous table"); }
        catch (...) {}
    } else {
        try { runtime_event("Rules coordinate table: invalid map size, retained previous table"); }
        catch (...) {}
    }
    context.eip = image + rules_error_rva;
}
}

std::array<HookRequest, 2> plans(std::uintptr_t base) {
    image = base;
    std::vector<std::uint8_t> rebuild{
        0xe8,0x44,0x2a,0x0f,0x00, 0xa1,0,0,0,0, 0x8b,0x88,0x4c,0x02,0,0,
        0xc1,0xe1,0x02, 0xe8,0x61,0x2a,0x0f,0x00,
    };
    const auto rules_address = base + rules_rva;
    std::memcpy(rebuild.data() + 6, &rules_address, sizeof(rules_address));
    return {{
        {"world_coordinate_rebuild", 0x18f337, std::move(rebuild), HookKind::mid_hook,
         reinterpret_cast<void*>(rebuild_for_rules), nullptr, feature, "ronmodbase"},
        {"world_coordinate_rules_error", rules_error_rva, {0xbe,0x01,0,0,0}, HookKind::guard,
         nullptr, nullptr, feature, "ronmodbase"},
    }};
}

void attach(unsigned minimum_entries_per_side) noexcept { minimum = minimum_entries_per_side; }

unsigned live_capacity(std::uintptr_t base) noexcept {
    const auto original = read<std::uintptr_t>(base + original_table_rva);
    const auto centered = read<std::uintptr_t>(base + centered_table_rva);
    if (!original || centered <= original) return 0;
    const auto bytes = centered - original;
    return bytes % sizeof(std::int32_t) == 0 ? bytes / sizeof(std::int32_t) : 0;
}
}
