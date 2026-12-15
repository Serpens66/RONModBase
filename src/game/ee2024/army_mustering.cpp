#include "game/ee2024/army_mustering.hpp"
#include "game/ee2024/simulation_work.hpp"

#include <algorithm>
#include <cstring>

namespace rf::army_mustering {
namespace {
constexpr std::uintptr_t army_lists = 0x809700, city_lists = 0x809960, leaders = 0xa3a390;
constexpr auto list_stride = 0x1c, leader_stride = 0x6eec;
constexpr auto max_armies = 16, max_cities_to_scan = 512;

std::uintptr_t image;
std::uint32_t population_per_unit, maximum_units;
thread_local RONModBaseArmyMusteringDiagnosticsV1 diagnostics{};

enum class Release { unverified, exempted, accepted, held };
struct Decision { Release result; std::uint32_t units{}; };

template<class T>
T field(std::uintptr_t object, unsigned offset) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(object + offset), sizeof value);
    return value;
}

struct PointerList {
    std::uintptr_t data{};
    int count{};

    std::uintptr_t at(int index) const noexcept {
        if (index < 0 || index >= count) return 0;
        const auto result = field<std::uintptr_t>(data, index * sizeof(std::uintptr_t));
        return result >= 0x10000 ? result : 0;
    }
};

PointerList list(std::uintptr_t global, int owner) noexcept {
    const auto descriptor = image + global + owner * list_stride;
    const auto count = field<int>(descriptor, 4);
    const auto capacity = field<int>(descriptor, 8);
    const auto data = field<std::uintptr_t>(descriptor, 0x10);
    if (count < 0 || count > capacity || data < 0x10000) return {};
    return {data, count};
}

Decision decide_release(std::uintptr_t army) noexcept {
    if (army < 0x10000) return {Release::unverified};
    const auto owner = field<std::int16_t>(army, 0x94);
    const auto slot = field<std::int16_t>(army, 2);
    if (owner < 0 || owner >= 8 || slot < 0 || slot >= max_armies ||
        list(army_lists, owner).at(slot) != army || !field<std::int16_t>(army, 0))
        return {Release::unverified};

    const auto leader = image + leaders + leader_stride * owner;
    if ((field<unsigned>(leader, 0) & 5) != 1 || field<int>(leader, 8) != owner) return {Release::unverified};
    const auto population_cap = field<int>(leader, 0x7e4);
    const auto population = field<int>(leader, 0x9e0);
    const auto units = field<int>(army, 0x10);
    if (population_cap <= 0 || population < 0 || units <= 0) return {Release::unverified};

    const auto unit_count = static_cast<std::uint32_t>(units);
    const auto target = std::min(maximum_units, static_cast<unsigned>(population_cap) / population_per_unit);
    if (target <= 12 || unit_count >= target) return {Release::accepted, unit_count};
    if (field<int>(army, 0x24) ||
        static_cast<std::int64_t>(population) * 8 >= static_cast<std::int64_t>(population_cap) * 7)
        return {Release::exempted};

    const auto cities = list(city_lists, owner);
    const auto count = field<int>(leader, 0x408);
    const auto source_slot = field<int>(army, 0x20);
    const auto source = cities.at(source_slot);
    if (!source || count <= source_slot || count > cities.count) return {Release::unverified};
    if (!(field<std::uint8_t>(source, 4) & 1) || field<std::int8_t>(source, 0x5e) != owner)
        return {Release::exempted};

    for (int i = 0; i < std::min(count, max_cities_to_scan); ++i) {
        const auto city = cities.at(i);
        if (!city) return {Release::unverified};
        if ((field<std::uint8_t>(city, 4) & 3) == 3 && field<std::int8_t>(city, 0x5e) == owner)
            return {Release::exempted};
    }
    return {Release::held};
}

void review_release(safetyhook::Context& context) noexcept {
    if (!population_per_unit || simulation_work::admitted_frame() < 0) return;
    if (!context.eax) {
        ++diagnostics.native_refusals;
        return;
    }
    const auto decision = decide_release(context.esi);
    switch (decision.result) {
    case Release::unverified: ++diagnostics.unverified_releases; break;
    case Release::exempted: ++diagnostics.exempted_releases; break;
    case Release::accepted:
        ++diagnostics.accepted_by_size;
        diagnostics.last_accepted_units = decision.units;
        break;
    case Release::held:
        ++diagnostics.held_by_size;
        context.eax = 0;
        break;
    }
}
}

std::array<HookRequest, 2> plans(std::uintptr_t base) {
    image = base;
    return {{
        {"army_muster_release_result", 0x2f4268, {0x85,0xc0,0x0f,0x84,0x81,0,0,0}, HookKind::mid_hook,
         reinterpret_cast<void*>(review_release), nullptr, feature, "ronmodbase"},
        {"army_muster_native_release_call", 0x2f4263, {0xe8,0x58,0x45,0,0}, HookKind::guard,
         nullptr, nullptr, feature, "ronmodbase"},
    }};
}

void attach(std::uint32_t divisor, std::uint32_t cap) noexcept {
    population_per_unit = divisor;
    maximum_units = cap;
    diagnostics = {};
}

bool read_diagnostics(RONModBaseArmyMusteringDiagnosticsV1& out) noexcept {
    if (!population_per_unit) return false;
    out = diagnostics;
    return true;
}
}
