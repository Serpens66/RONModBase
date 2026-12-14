#include "game/ee2024/caravan_search_resume.hpp"
#include "game/ee2024/path_search_budget.hpp"
#include "game/ee2024/selection_call.hpp"
#include "game/ee2024/simulation_work.hpp"

#include <algorithm>
#include <cstring>
#include <optional>

namespace rf::caravan_search_resume {
namespace {
constexpr char feature[] = "caravan_search_resume";
constexpr std::uintptr_t resume_site = 0x20d306;
constexpr std::uintptr_t native_build = 0x33db10;
constexpr std::uintptr_t caravan_lists = 0xa3a290;
constexpr std::size_t list_stride = 0x1c;
std::uintptr_t image;
std::uint32_t attempts, capacity, idle;
void* original_clear;
std::optional<path_search_budget::FrameQuota> quota;

struct TrackedSearch {
    void* caravan{};
    std::int16_t index{};
    std::uint8_t player{};
    std::int32_t last_frame{};
};
std::array<TrackedSearch, max_tracked_searches> tracked;
using Checkpoint = path_search_budget::FrameQuota::Checkpoint;
static_assert(sizeof(Checkpoint) == 8);

template<class T>
T read(const void* memory, std::size_t offset) noexcept {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(memory) + offset, sizeof(value));
    return value;
}

bool has_tree(const void* caravan) noexcept {
    return read<std::int32_t>(caravan, 0x20) && read<std::uintptr_t>(caravan, 0x28);
}

bool still_live(const TrackedSearch& slot) noexcept {
    if (slot.player >= 8 || slot.index < 0) return false;
    const auto* list = reinterpret_cast<const void*>(image + caravan_lists + slot.player * list_stride);
    const auto count = read<std::int32_t>(list, 4);
    const auto* entries = read<void* const*>(list, 0x10);
    return entries && slot.index < count && entries[slot.index] == slot.caravan && has_tree(slot.caravan);
}

TrackedSearch* find(void* caravan) noexcept {
    const auto active = std::span(tracked).first(capacity);
    const auto match = std::ranges::find(active, caravan, &TrackedSearch::caravan);
    return match == active.end() ? nullptr : &*match;
}

void prune(std::int32_t frame) noexcept {
    for (auto& slot : std::span(tracked).first(capacity)) {
        if (slot.caravan && (!still_live(slot) || (idle && frame >= slot.last_frame &&
            static_cast<std::uint32_t>(frame - slot.last_frame) > idle))) slot = {};
    }
}

void __fastcall clear_search(void* caravan, void*) {
    if (auto* slot = find(caravan)) *slot = {};
    reinterpret_cast<void(__thiscall*)(void*)>(original_clear)(caravan);
}

int __fastcall resume_search(void* caravan, void*) {
    const auto build_road = reinterpret_cast<int(__thiscall*)(void*)>(image + native_build);
    const auto frame = simulation_work::admitted_frame();
    if (frame < 0 || !quota) return build_road(caravan);
    if (quota->checkpoint(frame).spent == attempts) return 0;

    prune(frame);
    // Initial/restarted work needs a free tracking slot. An existing native
    // tree from a different call site may still run when tracking is full.
    if (capacity && !has_tree(caravan) && !find(nullptr)) return 0;
    if (!quota->charge()) return 0;

    const auto result = build_road(caravan);
    if (capacity && simulation_work::admitted_frame() == frame) {
        auto* slot = find(caravan);
        if (!slot) slot = find(nullptr);
        if (slot && has_tree(caravan)) {
            const TrackedSearch next{caravan, read<std::int16_t>(caravan, 8), read<std::uint8_t>(caravan, 0x0d), frame};
            *slot = still_live(next) ? next : TrackedSearch{};
        } else if (slot) {
            *slot = {};
        }
    }
    return result;
}

std::int32_t native_frame() noexcept {
    return simulation_work::frame(simulation_work::live_game(image));
}

std::uint32_t __stdcall write_budget(std::uint8_t* bytes, std::uint32_t length) noexcept {
    if (!quota || length != sizeof(Checkpoint)) return 0;
    const auto saved = quota->checkpoint(native_frame());
    std::memcpy(bytes, &saved, sizeof(saved));
    return 1;
}

std::uint32_t __stdcall validate_budget(const std::uint8_t* bytes, std::uint32_t length) noexcept {
    if (!quota || length != sizeof(Checkpoint)) return 0;
    Checkpoint saved;
    std::memcpy(&saved, bytes, sizeof(saved));
    return quota->accepts(saved, native_frame());
}

void __stdcall restore_budget(const std::uint8_t* bytes, std::uint32_t length) noexcept {
    // The engine reconstructs the caravan records without their native trees.
    tracked.fill({});
    if (!quota) return;
    if (length == sizeof(Checkpoint)) {
        Checkpoint saved;
        std::memcpy(&saved, bytes, sizeof(saved));
        if (quota->restore(saved, native_frame())) return;
    }
    quota->reset();
}
}

const RONModBaseSimulationStateV1 save_state{
    sizeof(save_state), 1, sizeof(Checkpoint), write_budget, validate_budget, restore_budget,
};

std::array<HookRequest, 2> plans(std::uintptr_t base) {
    image = base;
    return {{
        {"resume_caravan_road_from_work", resume_site, {0xe8,0x05,0x08,0x13,0x00}, HookKind::bytes, nullptr, nullptr,
         feature, "ronmodbase", selection_call::bytes(base + resume_site, reinterpret_cast<std::uintptr_t>(resume_search))},
        {"clear_caravan_road_search", 0x33de80, {0x56,0x8b,0xf1,0x57,0x8b,0x46,0x28}, HookKind::inline_hook,
         reinterpret_cast<void*>(clear_search), &original_clear, feature, "ronmodbase"},
    }};
}

void attach(std::uint32_t attempts_per_frame, std::uint32_t tracked_searches, std::uint32_t idle_frames) noexcept {
    attempts = attempts_per_frame;
    capacity = std::min(tracked_searches, max_tracked_searches);
    idle = idle_frames;
    tracked.fill({});
    if (attempts) quota.emplace(attempts, simulation_work::admitted_frame);
    else quota.reset();
}
}
