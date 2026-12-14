#include "game/ee2024/placement_checks.hpp"
#include "game/ee2024/local_game_message.hpp"
#include "core/platform.hpp"
#include "hooks/preserve_thread_state.hpp"

#include <algorithm>
#include <atomic>
#include <intrin.h>
#include <limits>
#include <stdexcept>
#include <utility>

namespace rf {
namespace {

constexpr std::uintptr_t world_slot = 0x8061d0;
constexpr std::uintptr_t leaders_slot = 0x8061e0;
constexpr std::uintptr_t console_slot = 0x806210;
constexpr std::uint32_t tile_call = 0x236bcc;
constexpr std::uint32_t placed_object_call = 0x23714c;
constexpr std::uint32_t territory_call = 0x23768b;
constexpr std::uint32_t call_size = 5;
std::atomic<PlacementChecks*> active{};
thread_local RONModBasePlacementCheckV1* tile_check{};

template<class T>
T read(std::uintptr_t address, std::size_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address + offset), sizeof(value));
    return value;
}

struct TileWorld {
    int width{};
    int height{};
    int block_width{};
    int block_height{};
    std::uintptr_t tiles{};
    std::uintptr_t blocks{};

    bool contains(int x, int y) const noexcept {
        return tiles && x >= 0 && y >= 0 && x < width && y < height;
    }
    std::uint16_t mask(int x, int y) const noexcept {
        return read<std::uint16_t>(tiles, 2 * (static_cast<std::size_t>(y) * width + x));
    }
};

TileWorld world_at(std::uintptr_t base) noexcept {
    const auto world = read<std::uintptr_t>(base + world_slot);
    if (!world) return {};
    const auto width = read<int>(world, 0x18);
    const auto height = read<int>(world, 0x1c);
    const auto block_width = read<int>(world);
    const auto block_height = read<int>(world, 4);
    if (width <= 0 || height <= 0 || block_width <= (width - 1) / 4 ||
        block_height <= (height - 1) / 4 ||
        std::uint64_t{static_cast<unsigned>(width)} * height > std::numeric_limits<std::size_t>::max() / 2 ||
        std::uint64_t{static_cast<unsigned>(block_width)} * block_height > std::numeric_limits<std::size_t>::max() / 28)
        return {};
    return {width, height, block_width, block_height, read<std::uintptr_t>(world, 0x138),
            read<std::uintptr_t>(world, 0x134)};
}

RONModBasePlacementCheckV1 event_for(std::uint32_t source, void* type, int x, int y, int player, int slot) noexcept {
    RONModBasePlacementCheckV1 event{};
    event.size = sizeof(event);
    event.source = source;
    event.type_index = read<int>(reinterpret_cast<std::uintptr_t>(type), 4);
    event.tile_x = x;
    event.tile_y = y;
    event.player = player;
    event.checked_slot = slot;
    event.blocker_owner = event.blocker_slot = -1;
    event.first_non_owned_block_x = event.first_non_owned_block_y = event.first_non_owned_region = -1;
    return event;
}

bool is_local(std::uintptr_t base, int player) noexcept {
    const auto console = read<std::uintptr_t>(base + console_slot);
    return player >= 0 && console && player == read<int>(console, 0x298);
}

__declspec(noinline) int __fastcall placed_object(void* objects, void*, int x, int y, int filter, int slot, int owner) {
    const auto base = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - placed_object_call - call_size;
    using Native = int(__thiscall*)(void*, int, int, int, int, int);
    const int result = reinterpret_cast<Native>(base + 0x258c80)(objects, x, y, filter, slot, owner);
    if (tile_check && result >= 0) {
        tile_check->blocker_slot = result;
        tile_check->blocker_owner = read<int>(reinterpret_cast<std::uintptr_t>(objects), 0x200);
    }
    return result;
}

__declspec(noinline) int __fastcall check_tile(void* type, void*, int x, int y, int player, int slot) {
    const auto base = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - tile_call - call_size;
    using Native = int(__thiscall*)(void*, int, int, int, int);
    const auto native = reinterpret_cast<Native>(base + 0x236db0);
    const auto* dispatch = active.load(std::memory_order_acquire);
    if (!dispatch || !is_local(base, player)) {
        auto* parent = std::exchange(tile_check, nullptr);
        const auto result = native(type, x, y, player, slot);
        tile_check = parent;
        return result;
    }

    auto event = event_for(RONMODBASE_PLACEMENT_TILE, type, x, y, player, slot);
    auto* parent = std::exchange(tile_check, &event);
    event.native_reason = native(type, x, y, player, slot);
    tile_check = parent;
    if (event.native_reason == 1) {
        const auto world = world_at(base);
        if (world.contains(x, y)) event.tile_mask = world.mask(x, y);
        if (event.blocker_slot >= 0)
            event.evidence = RONMODBASE_PLACEMENT_FOUND_OBJECT;
        else if ((event.tile_mask & 3) == 3)
            event.evidence = RONMODBASE_PLACEMENT_TILE_MARK;
    } else {
        event.blocker_slot = event.blocker_owner = -1;
    }
    if (event.native_reason) dispatch->notify(base, event);
    return event.native_reason;
}

void summarize_footprint(std::uintptr_t base, const void* type, RONModBasePlacementCheckV1& event) noexcept {
    const auto world = world_at(base);
    const auto leaders = read<std::uintptr_t>(base + leaders_slot);
    if (!leaders || !world.tiles || !world.blocks || event.player >= 10) return;

    const auto type_address = reinterpret_cast<std::uintptr_t>(type);
    const auto width = read<int>(type_address, 0x234);
    const auto height = read<int>(type_address, 0x238);
    if (width <= 0 || height <= 0) return;
    const auto x0 = std::max(0, event.tile_x), y0 = std::max(0, event.tile_y);
    const auto x1 = std::min<std::int64_t>(world.width, static_cast<std::int64_t>(event.tile_x) + width);
    const auto y1 = std::min<std::int64_t>(world.height, static_cast<std::int64_t>(event.tile_y) + height);
    const auto own = read<int>(leaders, static_cast<std::size_t>(event.player) * 0x6eec + 8);

    event.evidence = RONMODBASE_PLACEMENT_TERRITORY_FOOTPRINT;
    for (int x = x0; x < x1; ++x) {
        for (int y = y0; y < y1; ++y) {
            if ((world.mask(x, y) & 0x30) == 0x20) {
                ++event.water_tiles;
                continue;
            }
            const auto block_x = x / 4, block_y = y / 4;
            const auto block = world.blocks + 28 * (static_cast<std::size_t>(block_y) * world.block_width + block_x);
            const auto who = read<std::int8_t>(block, 0xf);
            if (who == own) {
                ++event.own_tiles;
                continue;
            }
            if (who == -1) ++event.unclaimed_tiles;
            else if (who < -1) ++event.reserved_tiles;
            else ++event.other_tiles;
            if (event.first_non_owned_block_x >= 0) continue;
            event.first_non_owned_block_x = block_x;
            event.first_non_owned_block_y = block_y;
            event.first_non_owned_region = read<std::int16_t>(block, 4);
        }
    }
}

__declspec(noinline) int __fastcall check_territory(void* type, void*, int x, int y, int player) {
    const auto base = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - territory_call - call_size;
    using Native = int(__thiscall*)(void*, int, int, int);
    const int result = reinterpret_cast<Native>(base + 0x2389c0)(type, x, y, player);
    const auto* dispatch = active.load(std::memory_order_acquire);
    if (result && dispatch && is_local(base, player)) {
        auto event = event_for(RONMODBASE_PLACEMENT_TERRITORY, type, x, y, player, -1);
        event.native_reason = result;
        summarize_footprint(base, type, event);
        dispatch->notify(base, event);
    }
    return result;
}

HookRequest replace_call(std::uintptr_t base, std::uint32_t site, std::vector<std::uint8_t> expected,
                         std::uintptr_t function, const char* name, const char* feature) {
    std::vector<std::uint8_t> bytes{0xe8, 0, 0, 0, 0};
    const auto displacement = function - (base + site + call_size);
    std::memcpy(bytes.data() + 1, &displacement, sizeof(displacement));
    return {name, site, std::move(expected), HookKind::bytes, nullptr, nullptr, feature, "ronmodbase", std::move(bytes)};
}

}

PlacementChecks::~PlacementChecks() {
    if (attached_) active.store(nullptr, std::memory_order_release);
}

void PlacementChecks::subscribe(std::uint32_t source, RONModBaseOnPlacementCheckV1Fn observer) {
    if (attached_ || !observer || source < 1 || source > observers_.size())
        throw std::invalid_argument("Invalid placement check subscription");
    observers_[source - 1].push_back(observer);
}

void PlacementChecks::remove_last(std::uint32_t source) noexcept {
    observers_[source - 1].pop_back();
}

void PlacementChecks::attach() {
    PlacementChecks* previous{};
    if (!active.compare_exchange_strong(previous, this, std::memory_order_release))
        throw std::logic_error("Placement check dispatcher is already in use");
    attached_ = true;
}

std::vector<HookRequest> PlacementChecks::plans(std::uintptr_t base, std::uint32_t source) {
    if (source == RONMODBASE_PLACEMENT_TILE) {
        constexpr auto feature = "placement_tile_check";
        return {
            replace_call(base, tile_call, {0xe8,0xdf,0x01,0,0}, reinterpret_cast<std::uintptr_t>(check_tile),
                         "observe_tile_check", feature),
            replace_call(base, placed_object_call, {0xe8,0x2f,0x1b,0x02,0},
                         reinterpret_cast<std::uintptr_t>(placed_object), "observe_placed_object_lookup", feature),
            {"placed_object_result", 0x237151, {0x85,0xc0,0x78,0x28,0x83,0x7d,0xfc,0,0x74,0x10},
             HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        };
    }
    constexpr auto feature = "placement_territory_check";
    return {
        replace_call(base, territory_call, {0xe8,0x30,0x13,0,0}, reinterpret_cast<std::uintptr_t>(check_territory),
                     "observe_territory_check", feature),
        {"territory_result", 0x237690, {0x83,0xf8,3,0x7c,0x0d}, HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    };
}

void PlacementChecks::notify(std::uintptr_t base, const RONModBasePlacementCheckV1& event) const noexcept {
    const PreserveThreadState preserve;
    std::array<char, game_message_capacity> first{};
    for (const auto observer : observers_[event.source - 1]) {
        std::array<char, game_message_capacity> message{};
        try { observer(&event, message.data(), static_cast<std::uint32_t>(message.size())); }
        catch (...) {
            runtime_event("placement_check: plugin observer failed");
            continue;
        }
        if (!first.front() && message.front() && strnlen(message.data(), message.size()) < message.size())
            first = message;
    }
    if (first.front()) show_local_game_message(base, first.data());
}

}
