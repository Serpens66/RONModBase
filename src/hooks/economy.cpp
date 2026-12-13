#include "hooks/economy.hpp"
#include "core/platform.hpp"
#include "hooks/buildings.hpp"
#include "hooks/preserve_thread_state.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstring>
#include <stdexcept>

namespace rf {
namespace {
std::atomic<EconomyDispatch*> dispatcher{};

template<class T>
T field(const void* ptr, std::size_t offset) noexcept {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(ptr) + offset, sizeof(value));
    return value;
}

std::uintptr_t game_base() noexcept { return reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)); }

void apply_income(EconomyDispatch* current, RONModBaseIncomeV1& event, std::int32_t* output) {
    const PreserveThreadState preserve;
    std::copy_n(output, RONMODBASE_RESOURCE_COUNT, event.native_income);
    current->income(event);
    std::ranges::copy(event.effective_income, output);
}

void __fastcall city_income(void* city, void*, std::int32_t* output, void* city_argument) {
    using Native = void(__thiscall*)(void*, std::int32_t*, void*);
    reinterpret_cast<Native>(game_base() + 0x337c60)(city, output, city_argument);
    const auto current = dispatcher.load(std::memory_order_acquire);
    if (!current || !output || !city || !(field<std::uint16_t>(city, 4) & 1)) return;
    const auto owner = field<std::int8_t>(city, 0x5e);
    const auto slot = field<std::int16_t>(city, 6);
    if (owner < 0 || slot < 0) return;
    RONModBaseIncomeV1 event{sizeof(event), RONMODBASE_INCOME_CITY, owner, slot, -1, 0, {}, {}, nullptr};
    apply_income(current, event, output);
}

void __fastcall oil_income(void* building, void*, std::int32_t* output, std::int32_t* scratch_a,
                           std::int32_t* scratch_b, int a, int b, int c) {
    const auto base = game_base();
    using Native = void(__thiscall*)(void*, std::int32_t*, std::int32_t*, std::int32_t*, int, int, int);
    reinterpret_cast<Native>(base + 0x22d360)(building, output, scratch_a, scratch_b, a, b, c);
    const auto current = dispatcher.load(std::memory_order_acquire);
    if (!current || !output || !is_live_building(base, building)) return;
    RONModBaseIncomeV1 event{sizeof(event), RONMODBASE_INCOME_OIL_WELL, field<std::uint8_t>(building, 9),
        field<std::int16_t>(building, 0x72), field<std::int16_t>(building, 0xa), field<std::uint16_t>(building, 0x30),
        {}, {}, nullptr};
    apply_income(current, event, output);
}

void queue_hook(safetyhook::Context& context) noexcept {
    const auto current = dispatcher.load(std::memory_order_acquire);
    const auto amount = std::bit_cast<std::int32_t>(context.edi);
    if (!current || amount <= 0) return;
    const PreserveThreadState preserve;
    const auto base = game_base();
    const auto building = reinterpret_cast<const void*>(context.ebx);
    const auto frame = reinterpret_cast<const std::byte*>(context.ebp);
    const auto index = field<std::int32_t>(frame, 8);
    const auto queued = field<std::int32_t>(frame - 0x18, 0);
    if (index < 0 || queued < 0 || !is_live_building(base, building) || index >= field<std::int32_t>(building, 0x88)) return;
    const auto entries = field<const void*>(building, 0x8c);
    const auto type = field<const void*>(building, 0x18);
    if (!entries || !type) return;
    const auto progress = field<std::int32_t>(frame - 0x1c, 0) == 1
        ? field<std::int32_t>(frame - 0x14, 0)
        : field<std::int32_t>(entries, static_cast<std::size_t>(index) * 0x14);
    RONModBaseQueueWorkV1 event{sizeof(event), field<std::uint8_t>(building, 9), field<std::int16_t>(building, 0x72),
        field<std::int16_t>(building, 0xa), field<std::uint16_t>(building, 0x30), field<std::int32_t>(type, 4),
        index, queued, progress, amount, amount, nullptr};
    current->queue_work(event);
    context.edi = static_cast<std::uint32_t>(event.effective_amount);
}

HookRequest income_plan(std::uintptr_t base, std::uint32_t site, std::vector<std::uint8_t> expected,
                        void* handler, const char* name) {
    std::vector<std::uint8_t> replacement{0xe8, 0, 0, 0, 0};
    const auto offset = reinterpret_cast<std::uintptr_t>(handler) - (base + site + replacement.size());
    std::memcpy(replacement.data() + 1, &offset, sizeof(offset));
    return {name, site, std::move(expected), HookKind::bytes, nullptr, nullptr, "leader_income", "ronmodbase",
            std::move(replacement)};
}
}

EconomyDispatch::~EconomyDispatch() {
    if (attached_) dispatcher.store(nullptr, std::memory_order_release);
}

void EconomyDispatch::attach() {
    EconomyDispatch* previous{};
    if (!dispatcher.compare_exchange_strong(previous, this, std::memory_order_release))
        throw std::logic_error("Economy dispatcher is already in use");
    attached_ = true;
}

void EconomyDispatch::subscribe(std::string_view owner, const RONModBaseEconomySubscriberV1& subscription) {
    if (attached_) throw std::logic_error("Economy dispatcher is already active");
    subscribers_.push_back({std::string(owner), subscription});
}

void EconomyDispatch::remove_last() noexcept { subscribers_.pop_back(); }

std::vector<HookRequest> EconomyDispatch::income_plans(std::uintptr_t base) {
    return {income_plan(base, 0x2cf190, {0xe8, 0xcb, 0x8a, 0x06, 0x00}, reinterpret_cast<void*>(city_income), "city_income"),
            income_plan(base, 0x2cf206, {0xe8, 0x55, 0xe1, 0xf5, 0xff}, reinterpret_cast<void*>(oil_income), "oil_well_income")};
}

HookRequest EconomyDispatch::queue_plan() {
    return {"building_queue_amount", 0x21e7bc, {0x8b, 0x75, 0x08, 0x3b, 0xb3, 0x88, 0x00, 0x00, 0x00},
            HookKind::mid_hook, reinterpret_cast<void*>(queue_hook), nullptr, "queue_work", "ronmodbase"};
}

void EconomyDispatch::income(RONModBaseIncomeV1& event) const {
    std::ranges::copy(event.native_income, event.effective_income);
    for (const auto& subscriber : subscribers_) {
        if (!subscriber.callbacks.choose_income) continue;
        std::array<std::int32_t, RONMODBASE_RESOURCE_COUNT> proposed;
        std::ranges::copy(event.native_income, proposed.begin());
        try {
            if (subscriber.callbacks.choose_income(&event, proposed.data()) && !event.accepted_owner &&
                !std::ranges::equal(proposed, event.native_income)) {
                event.accepted_owner = subscriber.owner.c_str();
                std::ranges::copy(proposed, event.effective_income);
            }
        } catch (...) { runtime_event("leader_income: plugin policy failed"); }
    }
    for (const auto& subscriber : subscribers_) {
        if (!subscriber.callbacks.observe_income) continue;
        try { subscriber.callbacks.observe_income(&event); }
        catch (...) { runtime_event("leader_income: plugin observer failed"); }
    }
}

void EconomyDispatch::queue_work(RONModBaseQueueWorkV1& event) const {
    for (const auto& subscriber : subscribers_) {
        if (!subscriber.callbacks.choose_queue) continue;
        try {
            const auto proposed = subscriber.callbacks.choose_queue(&event);
            if (!event.accepted_owner && proposed > 0 && proposed != event.native_amount &&
                static_cast<std::int64_t>(event.queue_progress) + proposed <= INT32_MAX) {
                event.accepted_owner = subscriber.owner.c_str();
                event.effective_amount = proposed;
            }
        } catch (...) { runtime_event("queue_work: plugin policy failed"); }
    }
    for (const auto& subscriber : subscribers_) {
        if (!subscriber.callbacks.observe_queue) continue;
        try { subscriber.callbacks.observe_queue(&event); }
        catch (...) { runtime_event("queue_work: plugin observer failed"); }
    }
}
}
