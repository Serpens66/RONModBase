#include "hooks/buildings.hpp"
#include "core/platform.hpp"
#include "game/ee2024/local_game_message.hpp"
#include "game/ee2024/mountain_site.hpp"
#include "hooks/preserve_thread_state.hpp"

#include <atomic>
#include <bit>
#include <cstring>
#include <stdexcept>

namespace rf {
namespace {
std::atomic<BuildingDispatch*> dispatcher{};
constexpr std::uintptr_t objects_global = 0x80618c;

template<class T>
T read(const void* ptr, std::size_t offset) noexcept {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(ptr) + offset, sizeof(value));
    return value;
}

std::uint32_t completion_source(std::uintptr_t caller) noexcept {
    switch (caller) {
    case 0x243669: return RONMODBASE_BUILDING_COMPLETED_BY_WORK;
    case 0x5f4ea5: return RONMODBASE_BUILDING_COMPLETED_BY_SCENARIO;
    case 0x3c38c3: return RONMODBASE_BUILDING_COMPLETED_BY_HURRY;
    default: return 0;
    }
}

struct LiveIdentity {
    int owner;
    int slot;
    std::uint16_t uid;
};

LiveIdentity identity(const void* object) noexcept {
    return {read<std::uint8_t>(object, 9), read<std::int16_t>(object, 0xa), read<std::uint16_t>(object, 0x30)};
}

int coord(const void* object, std::size_t offset) noexcept {
    return std::bit_cast<std::int32_t>(read<std::uint32_t>(object, offset) ^ 0x63637u);
}

const void* at_slot(const void* objects, LiveIdentity id) noexcept {
    if (!objects || id.owner < 0 || id.owner >= 10 || id.slot < 0 || read<std::int32_t>(objects, 0x1f4) != 1)
        return nullptr;
    const auto offset = static_cast<std::size_t>(id.owner) * 0x1c;
    const auto length = read<std::int32_t>(objects, 0x08 + offset);
    const auto capacity = read<std::int32_t>(objects, 0x0c + offset);
    if (id.slot >= length || length > capacity) return nullptr;
    const auto table = read<const void* const*>(objects, 0x14 + offset);
    return table ? table[id.slot] : nullptr;
}

bool is_concrete_building(std::uintptr_t base, const void* object) noexcept {
    return object && read<std::uintptr_t>(object, 0) == base + 0x742174 && (read<std::uint8_t>(object, 8) & 1);
}

class TrainingFrame {
    int* previous_;
public:
    static thread_local int* current;
    explicit TrainingFrame(int& discard_slot) noexcept
        : previous_(current) { current = &discard_slot; }
    ~TrainingFrame() { current = previous_; }
    TrainingFrame(const TrainingFrame&) = delete;
    TrainingFrame& operator=(const TrainingFrame&) = delete;
};

thread_local int* TrainingFrame::current{};

int __fastcall train_hook(void* building, void*, int type) {
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    return dispatcher.load(std::memory_order_acquire)->train(base, building, type);
}

void training_discard_hook(safetyhook::Context& context) noexcept {
    if (auto* slot = TrainingFrame::current)
        *slot = read<int>(reinterpret_cast<const void*>(context.ebp - 0x18), 0);
}

template<bool Wall>
void __fastcall activate_hook(void* building, void*, int transfer, int start_effects, int construction) {
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - base;
    const auto objects = reinterpret_cast<const void* const*>(base + objects_global);
    dispatcher.load(std::memory_order_acquire)->activate(Wall, building, objects, caller,
        transfer, start_effects, construction);
}

__declspec(noinline) int __fastcall check_hook(void* type, void*, int x, int y, int owner, int slot, int* gather_capacity) {
    const auto base = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - 0x24354e;
    return dispatcher.load(std::memory_order_acquire)->check_site(
        base + 0x236a50, type, x, y, owner, slot, gather_capacity, base);
}

void work_hook(safetyhook::Context& context) noexcept {
    const auto current = dispatcher.load(std::memory_order_acquire);
    if (!current) return;
    const PreserveThreadState preserve;
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto objects = *reinterpret_cast<const void* const*>(base + objects_global);
    auto& amount = *reinterpret_cast<std::int32_t*>(context.esp);
    amount = current->construction_work(reinterpret_cast<const void*>(context.ecx),
        reinterpret_cast<const void*>(context.edi), objects, amount);
}
}

int building_city(std::uintptr_t base, const void* objects, int owner, int slot, std::uint32_t uid) noexcept {
    const auto building = at_slot(objects, {owner, slot, 0});
    if (!is_concrete_building(base, building)) return -1;
    const auto id = identity(building);
    if (id.owner != owner || id.slot != slot || id.uid != uid) return -1;
    const auto city = read<std::int16_t>(building, 0x72);
    return city < 0 ? -1 : city;
}

int building_city(std::uintptr_t base, int owner, int slot, std::uint32_t uid) noexcept {
    return building_city(base, *reinterpret_cast<const void* const*>(base + objects_global), owner, slot, uid);
}

bool is_live_building(std::uintptr_t base, const void* building) noexcept {
    if (!is_concrete_building(base, building)) return false;
    return at_slot(*reinterpret_cast<const void* const*>(base + objects_global), identity(building)) == building;
}

BuildingDispatch::~BuildingDispatch() {
    if (attached_) dispatcher.store(nullptr, std::memory_order_release);
}

void BuildingDispatch::subscribe_training(RONModBaseOnUnitTrainingV1Fn observer) {
    if (attached_ || !observer) throw std::invalid_argument("Invalid unit training subscription");
    training_.push_back(observer);
}

void BuildingDispatch::remove_last_training() noexcept { training_.pop_back(); }

std::array<HookRequest, 2> BuildingDispatch::training_plans() {
    return {{
        {"building_unit_training", 0x22f9b0, {0x55,0x8b,0xec,0x6a,0xff}, HookKind::inline_hook,
         reinterpret_cast<void*>(train_hook), &original_train_, "unit_training", "ronmodbase"},
        {"discard_unit_after_failed_exit", 0x22ff08, {0x8b,0x0c,0x07,0x51,0xc7,0x04,0x24,0,0,0,0},
         HookKind::mid_hook, reinterpret_cast<void*>(training_discard_hook), nullptr, "unit_training", "ronmodbase"}
    }};
}

int BuildingDispatch::train(std::uintptr_t base, void* building, int type) const {
    using Train = int(__thiscall*)(void*, int);
    const auto original = reinterpret_cast<Train>(original_train_);
    const auto id = identity(building);
    const auto* building_type = read<const void*>(building, 0x18);
    RONModBaseUnitTrainingV1 event{sizeof(event), RONMODBASE_UNIT_TRAINING_FAILED, id.owner, id.slot, id.uid,
        building_type ? read<int>(building_type, 4) : -1, coord(building, 0x10), coord(building, 0x14),
        type, -1, 0, 0};
    int discard_slot{-1};
    {
        const TrainingFrame frame(discard_slot);
        event.native_result = original(building, type);
    }
    if (event.native_result >= 0) {
        event.outcome = RONMODBASE_UNIT_TRAINING_CREATED;
        event.unit_slot = event.native_result;
    } else if (discard_slot >= 0) {
        event.outcome = RONMODBASE_UNIT_TRAINING_EXIT_DISCARDED;
        event.unit_slot = discard_slot;
    }

    const auto* console = *reinterpret_cast<const void* const*>(base + 0x806210);
    event.local_player = console && read<int>(console, 0x298) == event.owner;
    const PreserveThreadState preserve;
    std::array<char, game_message_capacity> first{};
    for (const auto observer : training_) {
        std::array<char, game_message_capacity> message{};
        try { observer(&event, message.data(), static_cast<std::uint32_t>(message.size())); }
        catch (...) {
            runtime_event("unit_training: observer failed");
            continue;
        }
        if (!first.front() && message.front() && strnlen(message.data(), message.size()) < message.size())
            first = message;
    }
    if (event.local_player && first.front()) show_local_game_message(base, first.data());
    return event.native_result;
}

void BuildingDispatch::subscribe_completed(RONModBaseOnBuildingCompletedV1Fn completed) {
    if (attached_ || !completed) throw std::invalid_argument("Invalid building completion subscription");
    completed_.push_back(completed);
}

void BuildingDispatch::subscribe_check(std::string_view owner, const RONModBaseConstructionSubscriberV1& subscription) {
    if (attached_ || subscription.size != sizeof(subscription) || (!subscription.choose && !subscription.checked))
        throw std::invalid_argument("Invalid construction check subscription");
    policies_.push_back({std::string(owner), subscription});
}

void BuildingDispatch::subscribe_diagnostic(RONModBaseOnConstructionDiagnosticV1Fn observer) {
    if (attached_ || !observer) throw std::invalid_argument("Invalid construction diagnostic subscription");
    diagnostics_.push_back(observer);
}

void BuildingDispatch::remove_last_diagnostic() noexcept { diagnostics_.pop_back(); }

void BuildingDispatch::subscribe_work(std::string_view owner, const RONModBaseConstructionWorkSubscriberV1& subscription) {
    if (attached_ || subscription.size != sizeof(subscription) || (!subscription.choose && !subscription.observe))
        throw std::invalid_argument("Invalid construction work subscription");
    work_policies_.push_back({std::string(owner), subscription});
}

void BuildingDispatch::remove_last_work() noexcept { work_policies_.pop_back(); }

void BuildingDispatch::attach() {
    BuildingDispatch* previous{};
    if (!dispatcher.compare_exchange_strong(previous, this, std::memory_order_release))
        throw std::logic_error("Building dispatcher is already in use");
    attached_ = true;
}

std::vector<HookRequest> BuildingDispatch::completion_plans(std::uintptr_t base) {
    std::vector<std::uint8_t> wall{0x55, 0x8b, 0xec, 0xa1, 0, 0, 0, 0};
    const auto options = base + 0x806204;
    std::memcpy(wall.data() + 4, &options, sizeof(options));
    return {
        {"building_activation", 0x223e20, {0x55, 0x8b, 0xec, 0x6a, 0xff}, HookKind::inline_hook,
         reinterpret_cast<void*>(activate_hook<false>), &original_build_, "building_completed", "ronmodbase"},
        {"wall_activation", 0x23e4b0, std::move(wall), HookKind::inline_hook,
         reinterpret_cast<void*>(activate_hook<true>), &original_wall_, "building_completed", "ronmodbase"},
    };
}

HookRequest BuildingDispatch::check_plan(std::uintptr_t base) {
    constexpr std::uint32_t site = 0x243549;
    std::vector<std::uint8_t> replacement{0xe8, 0, 0, 0, 0};
    const auto offset = reinterpret_cast<std::uintptr_t>(check_hook) - (base + site + replacement.size());
    std::memcpy(replacement.data() + 1, &offset, sizeof(offset));
    return {"construction_start_site_check", site, {0xe8, 0x02, 0x35, 0xff, 0xff},
            HookKind::bytes, nullptr, nullptr, "construction_check", "ronmodbase", std::move(replacement)};
}

HookRequest BuildingDispatch::work_plan() {
    return {"construction_worker_amount", 0x1eef75, {0xe8, 0x56, 0x45, 0x05, 0x00}, HookKind::mid_hook,
            reinterpret_cast<void*>(work_hook), nullptr, "construction_work", "ronmodbase"};
}

int BuildingDispatch::construction_work(const void* building, const void* worker, const void* objects,
                                        int native_amount) const {
    if (native_amount <= 0 || !building || !worker || work_policies_.empty() ||
        !(read<std::uint8_t>(building, 8) & 1) || !(read<std::uint8_t>(worker, 8) & 1)) return native_amount;
    const auto site = identity(building);
    const auto builder = identity(worker);
    if (at_slot(objects, site) != building || at_slot(objects, builder) != worker) return native_amount;
    const auto type = read<const void*>(building, 0x18);
    if (!type) return native_amount;

    RONModBaseConstructionWorkV1 event{sizeof(event), site.owner, site.slot, site.uid,
        read<std::int32_t>(type, 4), coord(building, 0x10), coord(building, 0x14),
        builder.owner, builder.slot, builder.uid, native_amount, native_amount, nullptr};
    for (const auto& policy : work_policies_) {
        if (!policy.callbacks.choose) continue;
        try {
            const auto proposed = policy.callbacks.choose(&event);
            if (!event.accepted_owner && proposed > 0 && proposed != native_amount) {
                event.accepted_owner = policy.owner.c_str();
                event.effective_amount = proposed;
            }
        } catch (...) { runtime_event("construction_work: plugin policy failed"); }
    }
    for (const auto& policy : work_policies_) {
        if (!policy.callbacks.observe) continue;
        try { policy.callbacks.observe(&event); }
        catch (...) { runtime_event("construction_work: plugin observer failed"); }
    }
    return event.effective_amount;
}

int BuildingDispatch::check_site(std::uintptr_t original, void* type, int x, int y, int owner, int slot,
                                 int* gather_capacity, std::uintptr_t base) const {
    using NativeCheck = int(__thiscall*)(void*, int, int, int, int, int*);
    const auto native = reinterpret_cast<NativeCheck>(original);
    const auto reason = native(type, x, y, owner, slot, gather_capacity);
    if (policies_.empty() && diagnostics_.empty()) return reason;
    RONModBaseConstructionOutcomeV1 result{sizeof(result),
        {sizeof(result.check), owner, slot, read<std::int32_t>(type, 4), x, y, reason, nullptr}, -1, reason};
    if (reason >= 9 && reason <= 13 && slot >= 0 && !gather_capacity) {
        const PreserveThreadState preserve;
        for (const auto& policy : policies_) {
            if (!policy.callbacks.choose) continue;
            try {
                if (policy.callbacks.choose(&result.check) == RONMODBASE_CONSTRUCTION_RETRY_GATHER &&
                    !result.check.retry_owner) result.check.retry_owner = policy.owner.c_str();
            } catch (...) { runtime_event("construction_check: plugin policy failed"); }
        }
    }
    if (result.check.retry_owner) {
        result.retry_reason = native(type, x, y, owner, -1, nullptr);
        if (result.retry_reason == 0) result.effective_reason = 0;
    }
    const PreserveThreadState preserve;
    for (const auto& policy : policies_) {
        if (!policy.callbacks.checked) continue;
        try { policy.callbacks.checked(&result); }
        catch (...) { runtime_event("construction_check: plugin observer failed"); }
    }
    if (base && !diagnostics_.empty() && reason && (reason < 0x27 || reason > 0x2b))
        report_diagnostic(base, type, result);
    return result.effective_reason;
}

void BuildingDispatch::report_diagnostic(std::uintptr_t base, const void* type,
                                         const RONModBaseConstructionOutcomeV1& outcome) const {
    RONModBaseConstructionDiagnosticV1 event{};
    event.size = sizeof(event);
    event.outcome = outcome;
    event.mountain.range_index = event.mountain.distance = event.mountain.list_entries =
        event.mountain.first_excluding_owner = -1;
    const auto console = *reinterpret_cast<const void* const*>(base + 0x806210);
    const auto& check = outcome.check;
    event.local_player = console && check.owner >= 0 && read<int>(console, 0x298) == check.owner;
    if (event.local_player && check.type_index == 0x1a3) {
        const auto objects = *reinterpret_cast<const void* const*>(base + objects_global);
        const auto building = at_slot(objects, {check.owner, check.object_slot, 0});
        const bool same_foundation = is_concrete_building(base, building) &&
            identity(building).owner == check.owner && identity(building).slot == check.object_slot &&
            read<const void*>(building, 0x18) == type;
        const auto* list = same_foundation ? static_cast<const std::byte*>(building) + 0x98 : nullptr;
        event.mountain = inspect_mountain_site(base, check.coord_x, check.coord_y, check.owner, list);
    }

    std::array<char, game_message_capacity> first{};
    for (const auto observer : diagnostics_) {
        std::array<char, game_message_capacity> message{};
        try { observer(&event, message.data(), static_cast<std::uint32_t>(message.size())); }
        catch (...) {
            runtime_event("construction_check: diagnostic observer failed");
            continue;
        }
        if (!first.front() && message.front() && strnlen(message.data(), message.size()) < message.size())
            first = message;
    }
    if (event.local_player && first.front()) show_local_game_message(base, first.data());
}

void BuildingDispatch::activate(bool wall, void* building, const void* const* objects, std::uintptr_t caller,
                               int transfer, int start_effects, int construction) const {
    using NativeActivate = void(__thiscall*)(void*, int, int, int);
    const auto original = reinterpret_cast<NativeActivate>(wall ? original_wall_ : original_build_);
    const auto source = completion_source(caller);
    if (!source || completed_.empty() || transfer || !construction ||
        (read<std::uint8_t>(building, 8) & 5) != 1) {
        original(building, transfer, start_effects, construction);
        return;
    }
    const auto id = identity(building);
    const auto was_live = at_slot(*objects, id) == building;
    original(building, transfer, start_effects, construction);
    if (!was_live || at_slot(*objects, id) != building || (read<std::uint8_t>(building, 8) & 5) != 5 ||
        read<std::uint8_t>(building, 9) != id.owner || read<std::int16_t>(building, 0xa) != id.slot ||
        read<std::uint16_t>(building, 0x30) != id.uid) return;
    const auto type = read<const void*>(building, 0x18);
    if (!type) return;
    const RONModBaseBuildingCompletedV1 event{sizeof(event), source, id.owner, id.slot, id.uid,
        read<std::int32_t>(type, 4), coord(building, 0x10), coord(building, 0x14)};
    const PreserveThreadState preserve;
    for (const auto completed : completed_) {
        try { completed(&event); }
        catch (...) { runtime_event("building_completed: plugin observer failed"); }
    }
}
}
