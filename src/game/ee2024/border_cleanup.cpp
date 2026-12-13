#include "game/ee2024/border_cleanup.hpp"

#include <cstddef>
#include <cstring>

namespace rf::border_cleanup {
namespace {
constexpr std::uint32_t index_period = 1u << 16;
constexpr std::size_t grid_length_offset = 0x20;
constexpr std::size_t grid_address_offset = 0x2c;
constexpr std::size_t cell_size = 8;
constexpr std::size_t cell_nodes_offset = 4;

struct WideIndex {
    std::uint32_t position;
    std::uint32_t index;
};

struct IndexList {
    std::vector<WideIndex> wide;
    std::size_t next{};
    bool recording{true};
};

thread_local IndexList indices;

void record_index(safetyhook::Context& context) noexcept {
    const auto position = context.ecx;
    const auto index = context.edx;
    if (position == 0) {
        indices.wide.clear();
        indices.recording = true;
    }
    if (index < index_period || !indices.recording) return;

    try { indices.wide.push_back({position, index}); }
    catch (...) { indices.recording = false; }
}

bool has_nodes(const std::byte* grid, std::uint32_t index) noexcept {
    std::uintptr_t nodes;
    std::memcpy(&nodes, grid + index * cell_size + cell_nodes_offset, sizeof(nodes));
    return nodes != 0;
}

void restore_index(safetyhook::Context& context) noexcept {
    const auto* borders = reinterpret_cast<const std::byte*>(context.eax);
    std::int32_t length;
    std::memcpy(&length, borders + grid_length_offset, sizeof(length));
    if (length <= static_cast<std::int32_t>(index_period)) return;

    const std::byte* grid;
    std::memcpy(&grid, borders + grid_address_offset, sizeof(grid));
    const auto limit = static_cast<std::uint32_t>(length);
    const auto low = context.ecx;
    if (context.esi == 0) indices.next = 0;
    if (indices.next < indices.wide.size() && indices.wide[indices.next].position == context.esi) {
        const auto candidate = indices.wide[indices.next++].index;
        if (candidate < limit && candidate % index_period == low && has_nodes(grid, candidate)) {
            context.ecx = candidate;
            return;
        }
    }

    if (has_nodes(grid, low)) return;
    // Every nonempty alias has an entry in the native list. If recording stopped,
    // the native clear may visit aliases in a different order and still recycle each one.
    for (auto candidate = low + index_period; candidate < limit; candidate += index_period) {
        if (!has_nodes(grid, candidate)) continue;
        context.ecx = candidate;
        return;
    }
}
}

std::array<HookRequest, 4> plans() {
    return {{
        {"border_record_first_vertex", 0x481e04, {0x66, 0x89, 0x14, 0x48, 0x8b, 0x55, 0xec},
         HookKind::mid_hook, reinterpret_cast<void*>(record_index), nullptr, feature, "ronmodbase"},
        {"border_record_second_vertex", 0x481e6c, {0x66, 0x89, 0x14, 0x48, 0x8b, 0x55, 0xec},
         HookKind::mid_hook, reinterpret_cast<void*>(record_index), nullptr, feature, "ronmodbase"},
        {"border_restore_vertex_index", 0x4820ec, {0x8b, 0x40, 0x2c, 0x8b, 0x5c, 0xc8, 0x04},
         HookKind::mid_hook, reinterpret_cast<void*>(restore_index), nullptr, feature, "ronmodbase"},
        // A competing entry replacement could bypass the native lookup entirely.
        {"border_clear_entry", 0x4820d0, {0x55, 0x8b, 0xec, 0x51, 0x56},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    }};
}
}
