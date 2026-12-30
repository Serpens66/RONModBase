#include "object_lifetimes.hpp"
#ifdef RONMODBASE_LOAD_PROBE
#include "load_probe.hpp"
#endif
#include "game/ee2024/object_capacity.hpp"
#include "game/ee2024/map_size_profiles.hpp"
#include "hooks/preserve_thread_state.hpp"

#include <intrin.h>

#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>

namespace rf::object_lifetimes {
namespace {

static_assert(std::endian::native == std::endian::little);
constexpr std::array<std::uint8_t, 4> format{'O', 'B', 'J', 1};
constexpr std::size_t header_size = format.size() + sizeof(std::uint32_t);
constexpr std::size_t record_size = sizeof(std::uint32_t) + sizeof(std::uint16_t) + sizeof(std::uint64_t);
constexpr char feature[] = "object_lifetimes";
constexpr std::uintptr_t native_game_init = 0x18c480;
constexpr std::uint32_t saved_world_call = 0x184b52;
constexpr std::uint32_t fresh_world_call = 0x184db6;
constexpr std::uint32_t call_size = 5;
thread_local const void* initialized_game{};

std::uint64_t mix(std::uint64_t value) noexcept {
    // SplitMix64 finalizer. The checksum is a diagnostic, not a file integrity proof.
    value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
    value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
    return value ^ (value >> 31);
}

std::uint64_t contribution(int index, std::uint16_t uid, std::uint64_t generation) noexcept {
    const auto key = (std::uint64_t{static_cast<unsigned>(index)} << 16) | uid;
    return generation ? mix(mix(key) + generation) : 0;
}

template <class T>
T read(const void* data) noexcept {
    T value;
    std::memcpy(&value, data, sizeof(value));
    return value;
}

template <class T>
void write(void* data, T value) noexcept {
    std::memcpy(data, &value, sizeof(value));
}

void after_uid_assignment(safetyhook::Context& context) noexcept {
    const auto* object = reinterpret_cast<const std::uint8_t*>(context.edi);
    live_state().record(object[9], read<std::int16_t>(object + 0x0a), read<std::uint16_t>(object + 0x30));
}

// Game::run makes both calls with the same ABI. A save is reconstructed later by
// the shared save dispatcher, so its native preinitialization must stay hidden.
template <std::uint32_t Site>
__declspec(noinline) int __fastcall initialize_world(void* game, void*, int loading, int scenario, int editor) {
    const auto base = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - Site - call_size;
    auto& state = live_state();
    const bool fresh = Site == fresh_world_call && loading == 0;
    initialized_game = nullptr;
    {
        const PreserveThreadState preserve;
        if (fresh)
            state.begin_world_initialization();
        else
            state.invalidate();
    }
    using Init = int(__thiscall*)(void*, int, int, int);
    const object_capacity::WorldInitScope capacity_scope{game, fresh, !editor && !scenario};
    map_size_profiles::FreshStartScope map_size_scope{fresh && !editor && !scenario ? game : nullptr};
    int result = reinterpret_cast<Init>(base + native_game_init)(game, loading, scenario, editor);
#ifdef RONMODBASE_LOAD_PROBE
    result = xml_load_test::world(game, result, fresh && !editor && !scenario);
#endif
    map_size_scope.finish(base, result == 0);
    if (fresh) {
        if (auto* capacity = object_capacity::FreshInitialization::for_image(base))
            capacity->finish_fresh_initialization(game, result == 0);
        state.finish_world_initialization(result == 0);
    }
    if (!result && !editor) initialized_game = game;
#ifdef RONMODBASE_LOAD_PROBE
    if (initialized_game) xml_load_test::event("published");
#endif
    return result;
}

HookRequest replace_init_call(std::uintptr_t base, std::uint32_t site, std::vector<std::uint8_t> expected,
                              std::uintptr_t replacement) {
    std::vector<std::uint8_t> call{0xe8, 0, 0, 0, 0};
    write(call.data() + 1, replacement - (base + site + call_size));
    return {"object lifetime world initialization", site, std::move(expected), HookKind::bytes, nullptr, nullptr,
            feature, "ronmodbase", std::move(call)};
}

}

int State::key(int owner, int slot) noexcept {
    return owner >= 0 && owner < owners && slot >= 0 && slot < slots ? owner * slots + slot : -1;
}

void State::begin_new_world() noexcept {
    begin_world_initialization();
    finish_world_initialization(true);
}

void State::begin_world_initialization() noexcept {
    ++revision_;
    generations_.fill(0);
    recorded_slots_ = 0;
    digest_ = 0;
    phase_ = Phase::initializing;
}

void State::finish_world_initialization(bool succeeded) noexcept {
    phase_ = succeeded && phase_ == Phase::initializing ? Phase::active : Phase::inactive;
}

void State::invalidate() noexcept {
    ++revision_;
    phase_ = Phase::inactive;
}

void State::close_world() noexcept {
    // World::init closes the world before it creates the new map. Clear its
    // old slots while keeping the enclosing fresh initializer able to record.
    if (phase_ == Phase::initializing)
        begin_world_initialization();
    else
        invalidate();
}

bool State::record(int owner, int slot, std::uint16_t uid) noexcept {
    const auto index = key(owner, slot);
    if (phase_ == Phase::inactive || index < 0)
        return false;
    auto& generation = generations_[index];
    if (generation == std::numeric_limits<std::uint64_t>::max()) {
        invalidate();
        return false;
    }
    if (generation == 0)
        ++recorded_slots_;
    // Remove the previous slot value and mix the replacement without scanning the world every turn.
    digest_ ^= contribution(index, uids_[index], generation);
    ++generation;
    uids_[index] = uid;
    digest_ ^= contribution(index, uid, generation);
    return true;
}

std::uint64_t State::generation(int owner, int slot, std::uint16_t uid) const noexcept {
    const auto index = key(owner, slot);
    return phase_ == Phase::active && index >= 0 && uids_[index] == uid ? generations_[index] : 0;
}

std::uint32_t State::checksum() const noexcept {
    if (phase_ != Phase::active)
        return 0;
    const auto value = mix(digest_ + recorded_slots_ + 0x9e3779b97f4a7c15ULL);
    const auto folded = static_cast<std::uint32_t>(value ^ (value >> 32));
    return folded ? folded : 1;
}

std::size_t State::snapshot_size() const noexcept {
    return phase_ == Phase::active ? header_size + record_size * recorded_slots_ : 0;
}

std::size_t State::write_snapshot(std::span<std::uint8_t> output) const noexcept {
    const auto size = snapshot_size();
    if (!size || output.size() < size)
        return 0;
    std::ranges::copy(format, output.begin());
    write(output.data() + format.size(), static_cast<std::uint32_t>(recorded_slots_));

    auto* out = output.data() + header_size;
    for (int index = 0; index < entries; ++index) {
        if (!generations_[index])
            continue;
        write(out, static_cast<std::uint32_t>(index));
        write(out + sizeof(std::uint32_t), uids_[index]);
        write(out + sizeof(std::uint32_t) + sizeof(std::uint16_t), generations_[index]);
        out += record_size;
    }
    return size;
}

bool State::restore_snapshot(std::span<const std::uint8_t> input) noexcept {
    if (input.size() < header_size || !std::ranges::equal(format, input.first(format.size())))
        return false;
    const auto count = read<std::uint32_t>(input.data() + format.size());
    if (count > entries || input.size() != header_size + record_size * count)
        return false;

    // Read the complete candidate before publishing any entries. Strict ordering makes
    // duplicate keys invalid and leaves exactly one representation of a snapshot.
    const auto records = input.subspan(header_size);
    std::uint32_t previous{};
    for (std::size_t offset = 0; offset < records.size(); offset += record_size) {
        const auto* row = records.data() + offset;
        const auto index = read<std::uint32_t>(row);
        if (index >= entries || (offset && index <= previous) ||
            read<std::uint64_t>(row + sizeof(std::uint32_t) + sizeof(std::uint16_t)) == 0)
            return false;
        previous = index;
    }

    begin_new_world();
    for (std::size_t offset = 0; offset < records.size(); offset += record_size) {
        const auto* row = records.data() + offset;
        const auto index = read<std::uint32_t>(row);
        uids_[index] = read<std::uint16_t>(row + sizeof(std::uint32_t));
        generations_[index] = read<std::uint64_t>(row + sizeof(std::uint32_t) + sizeof(std::uint16_t));
        digest_ ^= contribution(static_cast<int>(index), uids_[index], generations_[index]);
    }
    recorded_slots_ = count;
    return true;
}

State& live_state() noexcept {
    static State state;
    return state;
}

bool on_world_thread(const void* game) noexcept {
    return game && initialized_game == game;
}

std::array<HookRequest, 6> world_start_plans(std::uintptr_t base) {
    return {{{"object lifetime saved-world arguments", 0x184b4a, {0x6a, 0, 0x6a, 0, 0x6a, 1, 0x8b, 0xcf},
              HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
             replace_init_call(base, saved_world_call, {0xe8, 0x29, 0x79, 0, 0},
                               reinterpret_cast<std::uintptr_t>(initialize_world<saved_world_call>)),
             {"object lifetime saved-world result", 0x184b57, {0x85, 0xc0, 0x74, 0x31},
              HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
             {"object lifetime fresh-world arguments", 0x184daf, {0x6a, 0, 0x50, 0x6a, 0, 0x8b, 0xcf},
              HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
             replace_init_call(base, fresh_world_call, {0xe8, 0xc5, 0x76, 0, 0},
                               reinterpret_cast<std::uintptr_t>(initialize_world<fresh_world_call>)),
             {"object lifetime fresh-world result", 0x184dbb, {0x85, 0xc0, 0x74, 0x47},
              HookKind::guard, nullptr, nullptr, feature, "ronmodbase"}}};
}

std::array<HookRequest, 2> plans() {
    return {{{"object lifetime UID assignment", 0x2477a7,
              {0x66, 0x8b, 0x81, 0xd4, 0x01, 0x00, 0x00, 0x66, 0x89, 0x47, 0x30, 0x33, 0xc0,
               0x66, 0xff, 0x81, 0xd4, 0x01, 0x00, 0x00}, HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
             {"object lifetime observation", 0x2477bb, {0x66, 0x89, 0x47, 0x32, 0x8b, 0x47, 0x44},
              HookKind::mid_hook, reinterpret_cast<void*>(after_uid_assignment), nullptr, feature, "ronmodbase"}}};
}

}
