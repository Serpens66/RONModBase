#include "command_feedback.hpp"

#include "command_outbox.hpp"
#include "object_lifetimes.hpp"
#include "selection_overflow.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>

namespace rf::command_feedback {
namespace {
constexpr unsigned sound_output = 0x57f7c3;
constexpr unsigned invalid_sound = 0x57f7cd;
constexpr unsigned invalid_order = 0x40;
constexpr int maximum_frame_age = 128;

constexpr std::array execution_returns{
    0x1e7358u, 0x1e743fu, 0x1ec0c0u, 0x1ec31fu, 0x1ecae5u, 0x1ed7aau, 0x1eda11u, 0x1eeaefu,
    0x1f1759u, 0x2218eeu, 0x22fd97u, 0x2719b3u, 0x271aa5u, 0x271c9du, 0x2731a1u, 0x273576u,
    0x27372du, 0x2fb79du, 0x2fb860u, 0x2fb904u, 0x2fba79u, 0x2fbc66u, 0x2fbd92u, 0x2fbf59u,
    0x2fc887u, 0x2fc8d9u, 0x2fc92bu, 0x2fc97du, 0x2fe685u, 0x2fe6fdu, 0x2ff10cu, 0x30047au,
    0x300632u, 0x300768u, 0x302dc3u, 0x303d68u, 0x30417bu, 0x3042e7u, 0x30432du, 0x304425u,
    0x30448fu, 0x304695u, 0x312706u, 0x31291eu
};

struct Epoch {
    command_outbox::LocalSession session;
    std::uint64_t lifetime_revision, selection_revision;
    bool operator==(const Epoch&) const noexcept = default;
};

struct Ticket {
    Epoch epoch{};
    std::uint64_t id{};
    std::uint32_t stamp{};
    std::int32_t frame{};
    std::size_t offset{}, length{};
    std::array<std::uint8_t, command_outbox::data_capacity> prefix{};
};

std::atomic<bool> enabled{};
std::atomic<std::uint64_t> requests{}, muted{};
thread_local std::array<Ticket, 64> tickets{};
thread_local std::uint64_t next_id{};
thread_local std::uintptr_t active{};

template<class T>
T read(std::uintptr_t address) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof value);
    return value;
}

Epoch epoch_at(std::uintptr_t base) noexcept {
    const auto session = command_outbox::local_session(base);
    if (!session.game || read<std::int32_t>(session.game + 0x55c) ||
        (read<std::uint8_t>(session.game + 0x823) & 8)) return {};
    return {session, object_lifetimes::live_state().revision(), selection_overflow::world_generation()};
}

void expire(const Epoch& epoch, std::int32_t frame) noexcept {
    for (auto& ticket : tickets)
        if (ticket.id && (ticket.epoch != epoch || frame < ticket.frame || frame - ticket.frame > maximum_frame_age))
            ticket.id = 0;
}

void count_request(safetyhook::Context& context) noexcept {
    // At entry the native prologue has not moved the category into the EBP frame.
    if (enabled.load(std::memory_order_relaxed) && read<unsigned>(context.esp + 4) == invalid_order)
        requests.fetch_add(1, std::memory_order_relaxed);
}

void suppress_output(safetyhook::Context& context) noexcept {
    if (!active || read<unsigned>(context.ebp + 8) != invalid_order) return;
    const auto caller = read<std::uintptr_t>(context.ebp + 4) - active;
    if (!std::ranges::binary_search(execution_returns, caller)) return;
    muted.fetch_add(1, std::memory_order_release);
    context.eip = active + invalid_sound;
}
}

void enable(bool value) noexcept { enabled.store(value, std::memory_order_release); }

bool read_diagnostics(RONModBaseForwardedOrderFeedbackV1& snapshot) noexcept {
    if (!enabled.load(std::memory_order_acquire)) return false;
    const auto skipped = muted.load(std::memory_order_acquire);
    snapshot = {requests.load(std::memory_order_relaxed), skipped};
    return true;
}

std::uint64_t before_append(std::uintptr_t base, std::uintptr_t package,
                            std::span<const std::uint8_t> payload) noexcept {
    if (!enabled.load(std::memory_order_relaxed) || package != base + command_outbox::package_rva || payload.empty()) return 0;
    const auto epoch = epoch_at(base);
    if (!epoch.session.game) return 0;
    const auto frame = read<std::int32_t>(epoch.session.game + 0x550);
    if (frame < 0) return 0;
    expire(epoch, frame);

    const auto offset = read<std::int16_t>(package + command_outbox::count_offset);
    if (offset < 0 || static_cast<std::size_t>(offset) + payload.size() > command_outbox::data_capacity) return 0;
    const auto stamp = read<std::uint32_t>(base + command_outbox::stamp_rva) + 1u;
    if (std::ranges::any_of(tickets, [stamp](const auto& entry) { return entry.id && entry.stamp == stamp; }))
        return 0;
    const auto available = std::ranges::find(tickets, std::uint64_t{0}, &Ticket::id);
    if (available == tickets.end()) return 0;
    if (++next_id == 0) ++next_id;
    available->epoch = epoch;
    available->id = next_id;
    available->stamp = stamp;
    available->frame = frame;
    available->offset = offset;
    available->length = payload.size();
    std::memcpy(available->prefix.data(), reinterpret_cast<const void*>(package + command_outbox::data_offset), offset);
    std::ranges::copy(payload, available->prefix.begin() + offset);
    return next_id;
}

void after_append(std::uint64_t ticket, bool appended) noexcept {
    if (!ticket || appended) return;
    const auto found = std::ranges::find(tickets, ticket, &Ticket::id);
    if (found != tickets.end()) found->id = 0;
}

Scope::Scope(std::uintptr_t base, std::uintptr_t package, const std::uint8_t* payload,
             std::size_t length) noexcept : previous_(active) {
    active = 0;
    if (!enabled.load(std::memory_order_relaxed)) return;
    const auto epoch = epoch_at(base);
    if (!epoch.session.game) {
        expire({}, -1);
        return;
    }
    if (!length || epoch.session.seat != read<int>(package + 4)) return;
    expire(epoch, read<std::int32_t>(epoch.session.game + 0x550));
    const auto start = package + command_outbox::data_offset;
    const auto offset = reinterpret_cast<std::uintptr_t>(payload) - start;
    if (offset >= command_outbox::data_capacity || length > command_outbox::data_capacity - offset) return;
    const auto stamp = read<std::uint32_t>(package);
    for (auto& entry : tickets) {
        if (!entry.id || entry.stamp != stamp || entry.offset != offset) continue;
        entry.id = 0;
        if (length == entry.length &&
            std::memcmp(reinterpret_cast<const void*>(start), entry.prefix.data(), offset + length) == 0)
            active = base;
        break;
    }
}

Scope::~Scope() { active = previous_; }

std::array<HookRequest, 3> plans() {
    constexpr auto feature = "forwarded_order_feedback";
    return {{
        {"count invalid order sound requests", 0x57f770, {0x55,0x8b,0xec,0x8b,0x45,0x08},
         HookKind::mid_hook, reinterpret_cast<void*>(count_request), nullptr, feature, "ronmodbase"},
        {"scope invalid order audio after variant selection", sound_output, {0xe8,0x68,0x03,0x00,0x00},
         HookKind::mid_hook, reinterpret_cast<void*>(suppress_output), nullptr, feature, "ronmodbase"},
        {"global sound invalid result", invalid_sound, {0x33,0xc0,0x5e,0x5d,0xc2,0x04,0x00},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    }};
}
}
