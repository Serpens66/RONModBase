#include "selection_orders.hpp"
#include "command_outbox.hpp"
#include "object_lifetimes.hpp"
#include "selection_spell.hpp"
#include "selection_unit_kind.hpp"

#include <algorithm>
#include <bit>
#include <bitset>
#include <cstring>
#include <utility>

namespace rf::selection_orders {

RONModBaseSelectionOverflowDiagnosticsV1& diagnostics() noexcept {
    thread_local RONModBaseSelectionOverflowDiagnosticsV1 snapshot{};
    return snapshot;
}
namespace {

constexpr std::uintptr_t objects_rva = 0x80618c;
constexpr std::uintptr_t units_rva = 0x80aeb0;
constexpr std::uintptr_t groups_rva = 0xa8d434;
constexpr std::uintptr_t building_range_end_rva = 0x8ab304;
using command_outbox::stamp_rva;
using command_outbox::package_rva;
using command_outbox::group_size;
using command_outbox::count_offset;
using command_outbox::data_offset;
using command_outbox::data_capacity;

constexpr int seat_count = 8;
constexpr std::size_t maximum_jobs = 16;
constexpr std::size_t maximum_recipients = 4096;
constexpr std::size_t native_group_count = command_outbox::group_capacity;
constexpr std::size_t slot_count = 32768;
constexpr std::uint8_t spell_opcode = 0x17;
constexpr std::uint8_t build_opcode = 0x19;
constexpr int build_size = 25;
constexpr int build_queue_offset = 21;
constexpr int build_at = 6;
constexpr std::int16_t swarm_size = 17;

template <class T>
T read(std::uintptr_t address) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

template <class T>
void write(std::uintptr_t address, const T& value) noexcept {
    std::memcpy(reinterpret_cast<void*>(address), &value, sizeof(value));
}

std::uintptr_t array_item(std::uintptr_t descriptor, int index, std::size_t stride) noexcept {
    const auto count = read<int>(descriptor + 4);
    const auto capacity = read<int>(descriptor + 8);
    const auto data = read<std::uintptr_t>(descriptor + 0x10);
    if (data < 0x10000 || index < 0 || index >= count || count > capacity)
        return 0;
    return data + static_cast<std::size_t>(index) * stride;
}

enum class TargetFields { none, object, local_object, trade_endpoints };
enum class RepeatPolicy { repeat, disband_all, independent_spell, selected_transports };

struct PayloadLayout {
    std::size_t size{};
    TargetFields targets{};
    RepeatPolicy policy{};
};

PayloadLayout payload_layout(std::span<const std::uint8_t> payload) noexcept {
    if (payload.empty())
        return {};
    switch (payload.front()) {
    case 0x02: return {5};                           // Stance
    case 0x03: return {13};                          // Form
    case 0x04: return {17, TargetFields::object};    // Attack
    case 0x05: return {13, TargetFields::object};    // SiegeAttack
    case 0x06: return {17, TargetFields::object};    // SwarmAround
    case 0x07: return {22};                          // MoveTo
    case 0x08: return {26};                          // MoveNear
    case 0x09: return {10};                          // AttackGround
    case 0x0a: return {10};                          // Patrol
    case 0x0b: return {25};                          // LaunchPatrol
    case 0x0c: return {1};                           // Halt
    case 0x0e: return {5};                           // SetTransport
    case 0x0f: return {9, TargetFields::local_object}; // BoardShip
    case 0x11: return {21, TargetFields::trade_endpoints};
    case 0x13: return {9, TargetFields::local_object}; // Gather
    case 0x14: return {13, TargetFields::object};     // Garrison
    case 0x15: return {5, TargetFields::none, RepeatPolicy::disband_all};
    case spell_opcode: return {21, TargetFields::none, RepeatPolicy::independent_spell};
    case build_opcode: return {build_size};
    case 0x1a: return {17, TargetFields::none, RepeatPolicy::selected_transports};
    case 0x1b: return {1};                           // Alarm
    case 0x1c: return {25, TargetFields::object};     // Flight
    case 0x1d: return {1};                           // StopSpell
    case 0x1e: return {13, TargetFields::object};     // Follow
    case 0x1f: return {13, TargetFields::object};     // Guard
    case 0x20: return {9};                           // UnitMask / AirRepeat
    case 0x23: return {1};                           // RecallAircraft
    case 0x24: return {1};                           // ScrambleAircraft
    default: return {};
    }
}

bool independent_spell(std::uintptr_t image, std::uintptr_t payload) noexcept {
    return read<std::int32_t>(payload + 1) == -1 && read<std::int32_t>(payload + 5) == -1 &&
           read<std::int32_t>(payload + 13) == 0 && read<std::int32_t>(payload + 17) == 0 &&
           selection_spell::independent_ability(image, read<std::int32_t>(payload + 9));
}

bool repeatable(std::uintptr_t image, const PayloadLayout& layout, std::uintptr_t payload) noexcept {
    switch (layout.policy) {
    case RepeatPolicy::repeat:
        return true;
    case RepeatPolicy::disband_all:
        // A single-object command must never disband a second object from an extra batch.
        return read<std::int32_t>(payload + 1) != 0;
    case RepeatPolicy::independent_spell:
        return independent_spell(image, payload);
    case RepeatPolicy::selected_transports:
        // This form visits group members. The targeted form operates on one container.
        return read<std::int32_t>(payload + 5) == -1 && read<std::int32_t>(payload + 9) == -1 &&
               read<std::int32_t>(payload + 13) == -1;
    }
    return false;
}

std::uintptr_t live_unit(std::uintptr_t image, int owner, int index) noexcept {
    const auto objects = read<std::uintptr_t>(image + objects_rva);
    if (!objects || owner < 0 || owner >= seat_count || index < 0 ||
        index >= read<int>(objects + 0x15c + owner * 4))
        return 0;
    const auto item = array_item(objects + 4 + owner * 0x1c, index, 4);
    const auto object = item ? read<std::uintptr_t>(item) : 0;
    return object >= 0x10000 && (read<std::uint8_t>(object + 8) & 1) != 0 &&
        read<std::uint8_t>(object + 9) == owner && read<std::int16_t>(object + 0x0a) == index ? object : 0;
}

std::uintptr_t unit_at(std::uintptr_t image, int owner, int index) noexcept {
    const auto item = array_item(image + units_rva + owner * 0x1c, index, 4);
    const auto unit = item ? read<std::uintptr_t>(item) : 0;
    return unit >= 0x10000 ? unit : 0;
}

bool military(std::uintptr_t image, int owner, int index) noexcept {
    if (!live_unit(image, owner, index))
        return false;
    const auto unit = unit_at(image, owner, index);
    const auto type = unit ? read<std::uintptr_t>(unit + 0x18) : 0;
    return type >= 0x10000 && selection_unit_kind::is_military(
        read<int>(type + 4), read<int>(type + 0x14));
}

bool eligible(std::uintptr_t image, const Recipient& member) noexcept {
    const auto object = live_unit(image, member.owner, member.index);
    if (!object || object != member.object || read<std::uint16_t>(object + 0x30) != member.uid)
        return false;
    const auto unit = unit_at(image, member.owner, member.index);
    if (!unit)
        return false;
    using Predicate = int (__thiscall *)(std::uintptr_t);
    const auto object_table = read<std::uintptr_t>(object);
    const auto unit_table = read<std::uintptr_t>(unit);
    if (object_table < 0x10000 || unit_table < 0x10000)
        return false;
    const auto is_unit = read<Predicate>(object_table + 0x18);
    const auto is_captain = read<Predicate>(unit_table + 0xe8);
    return is_unit && is_captain && is_unit(object) && is_captain(unit);
}

std::size_t receiver_slot_count(std::uintptr_t image, const Recipient& captain) noexcept {
    const auto objects = read<std::uintptr_t>(image + objects_rva);
    if (!objects)
        return 0;
    const auto unit_mark = read<int>(objects + 0x15c + captain.owner * 4);
    auto index = captain.index;
    int previous = -1;
    for (std::size_t count = 1; count <= native_group_count; ++count) {
        if (index >= unit_mark)
            return 0;
        const auto unit = unit_at(image, captain.owner, index);
        if (!unit || (count > 1 && read<std::int16_t>(unit + 0x8e) != previous))
            return 0;
        previous = index;
        index = read<std::int16_t>(unit + 0x90);
        if (index < 0)
            return count;
    }
    // A chain with no end within one native group is too large or cyclic.
    return 0;
}

struct GroupBatch {
    std::array<std::int16_t, native_group_count> slots{};
    std::size_t count{}, consumed{};
};

template<class Member, class Resolve, class StillOpen>
std::optional<GroupBatch> pack_group_prefix(std::uintptr_t image, std::span<const Member> members,
    Resolve resolve, StillOpen still_open) noexcept {
    GroupBatch batch;
    std::size_t receiver_slots{};
    while (batch.consumed < members.size() && receiver_slots < batch.slots.size()) {
        const auto member = members[batch.consumed];
        const auto live = resolve(member);
        if (!still_open()) return {};
        const auto occupied = live ? receiver_slot_count(image, *live) : 0;
        if (occupied > batch.slots.size() - receiver_slots) break;
        ++batch.consumed;
        if (occupied) {
            batch.slots[batch.count++] = static_cast<std::int16_t>(live->index);
            receiver_slots += occupied;
        }
    }
    return batch;
}

bool planned_group_order(std::uint8_t opcode) noexcept {
    return (opcode >= 0x02 && opcode <= 0x0b) || opcode == 0x0f || opcode == 0x14 ||
        opcode == 0x1c || opcode == 0x1e || opcode == 0x1f;
}

std::uintptr_t active_object(std::uintptr_t image, int owner, int index) noexcept {
    if (owner < 0 || owner >= 10 || index < 0 || index > 0x7fff) return 0;
    const auto objects = read<std::uintptr_t>(image + objects_rva);
    if (objects < 0x10000) return 0;
    const auto item = array_item(objects + 4 + owner * 0x1c, index, 4);
    const auto object = item ? read<std::uintptr_t>(item) : 0;
    return object >= 0x10000 && (read<std::uint8_t>(object + 8) & 1) &&
        read<std::uint8_t>(object + 9) == owner && read<std::int16_t>(object + 0x0a) == index ? object : 0;
}

std::uintptr_t resolve_exact(std::uintptr_t image, const object_lifetimes::State& lifetimes,
    const GroupOrderIdentity& id) noexcept {
    if (!id.generation || lifetimes.generation(id.owner, id.index, id.uid) != id.generation) return 0;
    const auto object = active_object(image, id.owner, id.index);
    return object && read<std::uint16_t>(object + 0x30) == id.uid ? object : 0;
}

RONModBaseNativeOrderIdentityV1 current_identity(const object_lifetimes::State& lifetimes,
    std::uintptr_t object, int owner, int slot) noexcept {
    const auto uid = read<std::uint16_t>(object + 0x30);
    return {static_cast<std::uint32_t>(owner), static_cast<std::uint32_t>(slot), uid, 0,
        lifetimes.generation(owner, slot, uid)};
}

}

std::uintptr_t primary_group(std::uintptr_t image, int seat) noexcept {
    return array_item(image + groups_rva, seat, group_size);
}

std::optional<TargetPosition> target_position(std::uintptr_t image, const object_lifetimes::State& lifetimes,
    int owner, int slot) noexcept {
    if (owner < 0 || owner >= 8 || slot < 0 || slot >= read<int>(image + building_range_end_rva)) return {};
    const auto object = active_object(image, owner, slot);
    if (!object) return {};
    const auto identity = current_identity(lifetimes, object, owner, slot);
    const auto coordinate = [object](std::size_t offset) {
        return std::bit_cast<std::int32_t>(read<std::uint32_t>(object + offset) ^ 0x63637u);
    };
    return TargetPosition{identity, coordinate(0x10), coordinate(0x14)};
}

std::optional<GroupOrderCapture> capture_planned_order(std::uintptr_t image, std::uintptr_t package,
    std::uintptr_t group, const command_outbox::LocalSession& session, const object_lifetimes::State& lifetimes,
    std::span<const std::uint8_t> payload, std::span<const Recipient> overflow,
    std::span<RONModBaseNativeOrderIdentityV1> output) noexcept {
    if (!session.game || !lifetimes.active() || package != image + package_rva || !group ||
        payload.empty() || !planned_group_order(payload.front()) ||
        group != array_item(image + groups_rva, session.seat, group_size) ||
        read<std::uint8_t>(group + 0x49) || read<std::uint8_t>(group + 0x4a) != session.owner) return {};
    const auto layout = payload_layout(payload);
    const auto stock_count = read<int>(group + 0x0c);
    const auto bytes_used = read<std::int16_t>(package + count_offset);
    if (layout.size != payload.size() || stock_count < 1 || stock_count > static_cast<int>(native_group_count) ||
        bytes_used < 3 || static_cast<std::size_t>(bytes_used) + payload.size() > data_capacity) return {};

    GroupOrderCapture capture{};
    if (layout.targets != TargetFields::none) {
        const auto address = reinterpret_cast<std::uintptr_t>(payload.data());
        const auto index = read<int>(address + 1);
        const auto owner = layout.targets == TargetFields::local_object ? session.owner : read<int>(address + 5);
        const auto object = active_object(image, owner, index);
        if (!object) return {};
        capture.target = current_identity(lifetimes, object, owner, index);
        if (!capture.target->generation) return {};
    }

    std::bitset<slot_count> seen;
    const auto add = [&](int slot, std::uintptr_t expected) {
        if (slot < 0 || static_cast<std::size_t>(slot) >= seen.size() || seen[slot]) return true;
        const auto object = active_object(image, session.owner, slot);
        if (!object || (expected && expected != object)) return true;
        const auto id = current_identity(lifetimes, object, session.owner, slot);
        const Recipient member{slot, session.owner, static_cast<std::uint16_t>(id.uid), object, 0, 0};
        if (!eligible(image, member)) return true;
        if (!id.generation || capture.count == output.size()) return false;
        output[capture.count++] = id;
        seen[slot] = true;
        return true;
    };
    for (int n = 0; n < stock_count; ++n)
        if (!add(read<std::int16_t>(group + 0x8cc + n * sizeof(std::int16_t)), 0)) return {};
    for (const auto& member : overflow)
        if (member.owner == session.owner && !add(member.index, member.object)) return {};
    return capture.count ? std::optional(capture) : std::nullopt;
}

GroupOrderReceipt append_planned_batch(std::uintptr_t image, const command_outbox::LocalSession& session,
    const object_lifetimes::State& lifetimes, std::uint64_t revision, std::span<const GroupOrderIdentity> members,
    std::span<const std::uint8_t> payload, const std::optional<GroupOrderIdentity>& target) noexcept {
    using Result = GroupOrderResult;
    const auto still_open = [&] {
        return session.game && lifetimes.active() && lifetimes.revision() == revision &&
            session == command_outbox::local_session(image);
    };
    if (!still_open()) return {Result::closed};
    if (members.empty() || members.size() > maximum_recipients ||
        payload.empty() || !planned_group_order(payload.front())) return {Result::refused};

    const auto layout = payload_layout(payload);
    if (layout.size != payload.size()) return {Result::refused};
    if (layout.targets == TargetFields::none) {
        if (target) return {Result::refused};
    } else {
        const auto bytes = reinterpret_cast<std::uintptr_t>(payload.data());
        const auto owner = layout.targets == TargetFields::local_object ? session.owner : read<int>(bytes + 5);
        if (!target || target->index != read<int>(bytes + 1) || target->owner != owner ||
            !resolve_exact(image, lifetimes, *target)) return {Result::refused};
    }
    if (read<std::int16_t>(image + package_rva + count_offset) != 0 ||
        !command_outbox::check_accept_issue(image)) return {Result::waiting};
    if (!still_open()) return {Result::closed};

    std::bitset<slot_count> seen;
    const auto batch = pack_group_prefix(image, members, [&](const GroupOrderIdentity& id) -> std::optional<Recipient> {
        if (id.owner != session.owner || id.index >= seen.size() || seen[id.index]) return {};
        const auto object = resolve_exact(image, lifetimes, id);
        if (!object) return {};
        Recipient member{id.index, id.owner, id.uid, object, id.generation, revision};
        if (!eligible(image, member)) return {};
        seen[id.index] = true;
        return member;
    }, still_open);
    if (!batch) return {Result::closed};
    if (!batch->count) return {Result::skipped, batch->consumed};

    using command_outbox::AppendResult;
    switch (command_outbox::append(image, session.owner, std::span(batch->slots).first(batch->count),
        payload, still_open)) {
    case AppendResult::appended: return {Result::appended, batch->consumed};
    case AppendResult::appended_before_close: return {Result::appended_before_close, batch->consumed};
    case AppendResult::closed: return {Result::closed};
    case AppendResult::waiting:
    case AppendResult::rejected: return {Result::waiting};
    }
    return {Result::closed};
}

Queue::Epoch Queue::current_epoch(std::uintptr_t image, std::uint64_t generation) noexcept {
    if (!generation) return {};
    const auto session = command_outbox::local_session(image);
    if (!session.game) return {};
    return {session.game, session.world, generation, session.seat, session.owner};
}


std::optional<Queue::Pending> Queue::prepare_append(std::uintptr_t image, std::uintptr_t package,
    std::uintptr_t group, std::span<const std::uint8_t> payload, std::span<const Recipient> overflow,
    std::uint64_t world_generation, TargetLookup lookup_target) const noexcept {
    if (overflow.empty()) return std::nullopt;
    auto& trace = diagnostics();
    auto& stage = trace.prepare;
    stage = {++trace.prepare_calls, world_generation, world_generation, 0, 0, -1, -1};
    stage.offered = static_cast<std::uint32_t>(overflow.size());
    stage.queue_depth = static_cast<std::uint32_t>(queue_.size());
    if (!payload.empty()) stage.opcode = payload.front();
    const auto refuse = [&](std::uint32_t reason) -> std::optional<Pending> {
        stage.reason = reason;
        return std::nullopt;
    };
    const auto layout = payload_layout(payload);
    if (draining_) return refuse(RONMODBASE_OVERFLOW_DIAG_BUSY);
    if (!layout.size || layout.size != payload.size()) return refuse(RONMODBASE_OVERFLOW_DIAG_PAYLOAD);
    if (!group || package != image + package_rva) return refuse(RONMODBASE_OVERFLOW_DIAG_ISSUER);
    const auto epoch = current_epoch(image, world_generation);
    if (!epoch.game) return refuse(RONMODBASE_OVERFLOW_DIAG_SESSION);
    stage.frame = read<std::int32_t>(epoch.game + 0x550);
    if (queue_.size() == maximum_jobs && queue_.front().epoch_ == epoch)
        return refuse(RONMODBASE_OVERFLOW_DIAG_QUEUE_FULL);
    if (group != array_item(image + groups_rva, epoch.seat, group_size) ||
        read<std::uint8_t>(group + 0x4a) != epoch.owner)
        return refuse(RONMODBASE_OVERFLOW_DIAG_GROUP);

    const auto stock_count = read<int>(group + 0x0c);
    const auto package_count = read<std::int16_t>(package + count_offset);
    const auto length = static_cast<std::int16_t>(payload.size());
    stage.package_size = package_count;
    if (stock_count <= 0 || stock_count > static_cast<int>(native_group_count))
        return refuse(RONMODBASE_OVERFLOW_DIAG_GROUP);
    if (package_count < 3 || package_count + length > data_capacity)
        return refuse(RONMODBASE_OVERFLOW_DIAG_PACKAGE_SIZE);

    const auto payload_address = reinterpret_cast<std::uintptr_t>(payload.data());
    if (!repeatable(image, layout, payload_address))
        return refuse(RONMODBASE_OVERFLOW_DIAG_PAYLOAD);

    Pending pending;
    const auto target_count = layout.targets == TargetFields::trade_endpoints ? 2u :
                              layout.targets == TargetFields::none ? 0u : 1u;
    for (unsigned i = 0; i < target_count; ++i) {
        const auto address = payload_address + 1 + i * 8;
        const auto index = read<std::int32_t>(address);
        const auto owner = layout.targets == TargetFields::local_object ? epoch.owner :
                           read<std::int32_t>(address + 4);
        // Native Trade accepts an absent second endpoint.
        if (i == 1 && (index < 0 || owner < 0))
            continue;
        if (!lookup_target || index < 0 || owner < 0)
            return refuse(RONMODBASE_OVERFLOW_DIAG_TARGET);
        const auto target = lookup_target(owner, index);
        if (!target || !target->object || target->index != index || target->owner != owner ||
            target->world_generation != epoch.generation)
            return refuse(RONMODBASE_OVERFLOW_DIAG_TARGET);
        pending.targets_[pending.target_count_++] = *target;
    }
    pending.epoch_ = epoch;
    pending.image_ = image;
    pending.package_ = package;
    pending.revision_ = revision_;
    pending.diagnostic_order_ = stage.order;
    pending.stamp_ = read<std::uint32_t>(image + stamp_rva);
    pending.package_stamp_ = read<std::uint32_t>(package);
    pending.size_ = package_count;
    pending.length_ = length;
    if (payload.front() == build_opcode)
        pending.build_phase_ = BuildPhase::unsealed;
    std::copy(payload.begin(), payload.end(), pending.payload_.begin());

    // W48 uses the first 128 stock members to decide whether to forward to military only.
    std::bitset<slot_count> seen;
    bool military_only = false;
    for (int i = 0; i < stock_count; ++i) {
        const auto index = read<std::int16_t>(group + 0x8cc + i * 2);
        if (index >= 0) {
            seen.set(index);
            military_only = military_only || military(image, epoch.owner, index);
        }
    }

    try {
        pending.recipients_.reserve(std::min(maximum_recipients, overflow.size()));
        for (const auto& member : overflow) {
            if (member.owner != epoch.owner || member.world_generation != epoch.generation ||
                !member.object || member.index < 0 || member.index >= static_cast<int>(slot_count)) {
                ++stage.identity_filtered;
                continue;
            }
            if (seen.test(member.index)) {
                ++stage.duplicate_filtered;
                continue;
            }
            if (military_only && !military(image, member.owner, member.index)) {
                ++stage.military_filtered;
                continue;
            }
            pending.recipients_.push_back(member);
            seen.set(member.index);
            if (pending.recipients_.size() == maximum_recipients)
                break;
        }
    } catch (...) {
        return refuse(RONMODBASE_OVERFLOW_DIAG_ALLOCATION);
    }
    stage.selected = static_cast<std::uint32_t>(pending.recipients_.size());
    if (pending.recipients_.empty())
        return refuse(RONMODBASE_OVERFLOW_DIAG_FILTERED);
    stage.reason = RONMODBASE_OVERFLOW_DIAG_PREPARED;
    return std::optional<Pending>{std::move(pending)};
}

void Queue::commit_append(Pending&& pending, bool native_accepted, std::uint64_t world_generation) noexcept {
    auto& trace = diagnostics();
    ++trace.commit_calls;
    auto& stage = trace.commit;
    stage = {pending.diagnostic_order_, world_generation, pending.epoch_.generation, 0, 0, -1, -1};
    stage.opcode = pending.payload_[0];
    stage.offered = static_cast<std::uint32_t>(pending.recipients_.size());
    stage.queue_depth = static_cast<std::uint32_t>(queue_.size());
    const auto image = std::exchange(pending.image_, 0);
    if (draining_) {
        stage.reason = RONMODBASE_OVERFLOW_DIAG_BUSY;
        return;
    }
    if (!native_accepted) {
        stage.reason = RONMODBASE_OVERFLOW_DIAG_NATIVE_REFUSED;
        return;
    }
    if (!image || pending.recipients_.empty() || pending.revision_ != revision_ ||
        pending.epoch_ != current_epoch(image, world_generation)) {
        stage.reason = RONMODBASE_OVERFLOW_DIAG_SESSION;
        return;
    }
    stage.frame = read<std::int32_t>(pending.epoch_.game + 0x550);
    if (pending.stamp_ != read<std::uint32_t>(image + stamp_rva) ||
        pending.package_stamp_ != read<std::uint32_t>(pending.package_)) {
        stage.reason = RONMODBASE_OVERFLOW_DIAG_STAMP;
        return;
    }
    const auto size = read<std::int16_t>(pending.package_ + count_offset);
    const auto expected = pending.size_ + pending.length_;
    stage.package_size = size;
    if (size < expected || size > expected + 2 || size > data_capacity ||
        std::memcmp(reinterpret_cast<const void*>(pending.package_ + data_offset + pending.size_),
                    pending.payload_.data(), pending.length_) != 0) {
        stage.reason = RONMODBASE_OVERFLOW_DIAG_COMMIT_BYTES;
        return;
    }
    if (!queue_.empty() && queue_.front().epoch_ != pending.epoch_)
        queue_.clear();
    if (queue_.size() == maximum_jobs) {
        stage.reason = RONMODBASE_OVERFLOW_DIAG_QUEUE_FULL;
        return;
    }
    pending.image_ = image;
    try {
        queue_.push_back(std::move(pending));
        stage.reason = RONMODBASE_OVERFLOW_DIAG_QUEUED;
        stage.selected = stage.offered;
        stage.queue_depth = static_cast<std::uint32_t>(queue_.size());
    } catch (...) {
        // The original native append already succeeded. Leave it intact.
        stage.reason = RONMODBASE_OVERFLOW_DIAG_ALLOCATION;
    }
    pending.image_ = 0;
}

void Queue::seal_builds(std::uintptr_t image, std::uintptr_t package, std::uint64_t world_generation) noexcept {
    if (draining_ || queue_.empty() || package != image + package_rva)
        return;
    const auto epoch = current_epoch(image, world_generation);
    if (!epoch.game || read<int>(package + 4) != epoch.seat)
        return;
    const auto stamp = read<std::uint32_t>(package);
    const auto size = read<std::int16_t>(package + count_offset);
    for (auto it = queue_.begin(); it != queue_.end();) {
        auto& order = *it;
        if (order.build_phase_ != BuildPhase::unsealed) {
            ++it;
            continue;
        }
        // The normal native seal increments the still-open local package once and publishes its stamp.
        if (order.epoch_ != epoch || order.image_ != image || order.stamp_ + 1 != stamp ||
            size > data_capacity || order.size_ + build_size > size ||
            std::memcmp(reinterpret_cast<const void*>(package + data_offset + order.size_),
                        order.payload_.data(), build_size) != 0) {
            it = queue_.erase(it);
            continue;
        }
        order.sealed_stamp_ = stamp;
        order.build_phase_ = BuildPhase::sealed;
        ++it;
    }
}

std::uint64_t Queue::begin_build(std::uintptr_t image, std::uintptr_t package, const std::uint8_t* payload,
    std::uint64_t world_generation) noexcept {
    if (draining_ || queue_.empty() || !package || !payload)
        return 0;
    const auto epoch = current_epoch(image, world_generation);
    if (!epoch.game || read<int>(package + 4) != epoch.seat)
        return 0;
    const auto data = package + data_offset;
    const auto address = reinterpret_cast<std::uintptr_t>(payload);
    if (address < data || address - data > data_capacity - build_size ||
        read<std::int16_t>(package + count_offset) < build_size)
        return 0;
    const auto offset = static_cast<int>(address - data);
    const auto stamp = read<std::uint32_t>(package);
    for (auto& order : queue_) {
        if (order.build_phase_ != BuildPhase::sealed || order.epoch_ != epoch || order.image_ != image ||
            order.sealed_stamp_ != stamp || order.size_ != offset ||
            std::memcmp(payload, order.payload_.data(), build_size) != 0)
            continue;
        order.build_phase_ = BuildPhase::receiving;
        order.build_ticket_ = ++next_build_ticket_;
        return order.build_ticket_;
    }
    return 0;
}

void Queue::placed_build(std::uint64_t ticket, int index, int owner, int queue_pos,
    std::uint64_t world_generation, TargetLookup lookup_target) noexcept {
    if (!ticket)
        return;
    for (auto& order : queue_) {
        if (order.build_ticket_ != ticket || order.build_phase_ != BuildPhase::receiving)
            continue;
        const auto address = reinterpret_cast<std::uintptr_t>(order.payload_.data());
        if (order.target_count_ || index < 0 || !lookup_target || order.epoch_.owner != owner ||
            order.epoch_ != current_epoch(order.image_, world_generation) ||
            queue_pos != read<std::int32_t>(address + build_queue_offset)) {
            order.build_phase_ = BuildPhase::rejected;
            return;
        }
        const auto target = lookup_target(owner, index);
        if (!target || !target->object || target->index != index || target->owner != owner ||
            target->world_generation != world_generation) {
            order.build_phase_ = BuildPhase::rejected;
            return;
        }
        order.targets_[0] = *target;
        order.target_count_ = 1;
        return;
    }
}

void Queue::end_build(std::uint64_t ticket) noexcept {
    if (!ticket)
        return;
    const auto found = std::find_if(queue_.begin(), queue_.end(), [ticket](const Pending& order) {
        return order.build_ticket_ == ticket;
    });
    if (found == queue_.end())
        return;
    auto& order = *found;
    if (order.build_phase_ != BuildPhase::receiving || !order.target_count_) {
        queue_.erase(found);
        return;
    }
    const auto address = reinterpret_cast<std::uintptr_t>(order.payload_.data());
    const auto queue_pos = read<std::int32_t>(address + build_queue_offset);
    write(address, std::uint8_t{0x06});
    write(address + 1, static_cast<std::int32_t>(order.targets_[0].index));
    write(address + 5, static_cast<std::int32_t>(order.targets_[0].owner));
    write(address + 9, queue_pos);
    write(address + 13, static_cast<std::int32_t>(build_at));
    order.length_ = swarm_size;
    order.build_phase_ = BuildPhase::none;
    order.build_ticket_ = 0;
}

void Queue::finish_build_package(std::uintptr_t image, std::uintptr_t package,
    std::uint64_t world_generation) noexcept {
    if (draining_ || queue_.empty() || !package)
        return;
    const auto epoch = current_epoch(image, world_generation);
    if (!epoch.game || read<int>(package + 4) != epoch.seat)
        return;
    const auto stamp = read<std::uint32_t>(package);
    std::erase_if(queue_, [&](const Pending& order) {
        // The normal local FIFO can finish this stamped package at most once.
        return order.build_phase_ != BuildPhase::unsealed && order.build_phase_ != BuildPhase::none &&
               order.epoch_ == epoch && order.image_ == image &&
               stamp - order.sealed_stamp_ < 0x80000000u;
    });
}

DrainResult Queue::drain(std::uintptr_t image, std::uint64_t world_generation, IsLive is_live,
                         DrainWindow window) noexcept {
    auto& trace = diagnostics();
    if (window == DrainWindow::before_turn) ++trace.before_calls;
    else ++trace.after_calls;
    if (draining_ || queue_.empty())
        return DrainResult::idle;

    const auto& front = queue_.front();
    RONModBaseSelectionOverflowStageV1 stage{front.diagnostic_order_, world_generation,
        front.epoch_.generation, 0, 0, -1, -1};
    stage.opcode = front.payload_[0];
    stage.offered = static_cast<std::uint32_t>(front.recipients_.size() - front.next_);
    const auto finish = [&](DrainResult result, std::uint32_t reason) {
        stage.reason = reason;
        stage.queue_depth = static_cast<std::uint32_t>(queue_.size());
        auto& current = window == DrainWindow::before_turn ? trace.before_turn : trace.after_turn;
        current = stage;
        if (result == DrainResult::appended || result == DrainResult::discarded) trace.drain_terminal = stage;
        return result;
    };
    const auto epoch = current_epoch(image, world_generation);
    if (!epoch.game || front.epoch_ != epoch || front.image_ != image) {
        reset();
        return finish(DrainResult::discarded, RONMODBASE_OVERFLOW_DIAG_SESSION);
    }
    const auto package = image + package_rva;
    const auto frame = read<std::uint32_t>(epoch.game + 0x550);
    stage.frame = static_cast<std::int32_t>(frame);
    if (!is_live) return finish(DrainResult::waiting, RONMODBASE_OVERFLOW_DIAG_ISSUER);
    stage.package_size = read<std::int16_t>(package + count_offset);
    if (stage.package_size != 0) return finish(DrainResult::waiting, RONMODBASE_OVERFLOW_DIAG_PACKAGE_BUSY);
    if (last_drain_epoch_ == epoch && last_drain_frame_ == frame)
        return finish(DrainResult::waiting, RONMODBASE_OVERFLOW_DIAG_FRAME_USED);

    if (front.build_phase_ == BuildPhase::unsealed) {
        // This package was cleared without reaching a normal seal.
        queue_.pop_front();
        return finish(DrainResult::discarded, RONMODBASE_OVERFLOW_DIAG_BUILD_UNSEALED);
    }
    if (front.build_phase_ != BuildPhase::none)
        return finish(DrainResult::waiting, RONMODBASE_OVERFLOW_DIAG_BUILD_WAITING);

    struct DrainScope {
        bool& active;
        ~DrainScope() { active = false; }
    };
    draining_ = true;
    const DrainScope scope{draining_};
    const auto revision = revision_;
    if (!command_outbox::check_accept_issue(image))
        return finish(DrainResult::waiting, RONMODBASE_OVERFLOW_DIAG_NATIVE_REFUSED);
    if (revision != revision_ || epoch != current_epoch(image, world_generation))
        return finish(DrainResult::discarded, RONMODBASE_OVERFLOW_DIAG_SESSION);

    last_drain_epoch_ = epoch;
    last_drain_frame_ = frame;
    auto& order = queue_.front();
    if (order.payload_[0] == spell_opcode &&
        !independent_spell(image, reinterpret_cast<std::uintptr_t>(order.payload_.data()))) {
        queue_.pop_front();
        return finish(DrainResult::discarded, RONMODBASE_OVERFLOW_DIAG_PAYLOAD);
    }
    for (std::size_t i = 0; i < order.target_count_; ++i) {
        const auto target = order.targets_[i];
        const auto valid = is_live(target);
        if (revision != revision_)
            return finish(DrainResult::discarded, RONMODBASE_OVERFLOW_DIAG_SESSION);
        if (!valid) {
            queue_.pop_front();
            return finish(DrainResult::discarded, RONMODBASE_OVERFLOW_DIAG_TARGET);
        }
    }
    const auto tail = std::span<const Recipient>(order.recipients_).subspan(order.next_);
    const auto batch = pack_group_prefix(image, tail, [&](const auto& member) -> std::optional<Recipient> {
        if (is_live(member) && eligible(image, member)) return member;
        ++stage.identity_filtered;
        return {};
    }, [&] { return revision == revision_; });
    if (!batch) return finish(DrainResult::discarded, RONMODBASE_OVERFLOW_DIAG_SESSION);
    stage.selected = static_cast<std::uint32_t>(batch->count);
    if (!batch->count) {
        queue_.pop_front();
        return finish(DrainResult::discarded, RONMODBASE_OVERFLOW_DIAG_NO_BATCH);
    }

    const auto cursor = order.next_ + batch->consumed;
    const auto length = order.length_;
    const auto payload = order.payload_;
    using command_outbox::AppendResult;
    const auto result = command_outbox::append(image, epoch.owner, std::span(batch->slots).first(batch->count),
        std::span(payload).first(static_cast<std::size_t>(length)), [&] {
            return revision == revision_ && epoch == current_epoch(image, world_generation);
        });
    if (result == AppendResult::waiting)
        return finish(DrainResult::waiting, RONMODBASE_OVERFLOW_DIAG_APPEND_WAITING);
    if (result == AppendResult::closed || result == AppendResult::appended_before_close) {
        if (revision == revision_)
            reset();
        if (result == AppendResult::appended_before_close)
            return finish(DrainResult::appended, RONMODBASE_OVERFLOW_DIAG_APPENDED_BEFORE_CLOSE);
        return finish(DrainResult::discarded, RONMODBASE_OVERFLOW_DIAG_APPEND_CLOSED);
    }
    if (result == AppendResult::rejected) {
        queue_.pop_front();
        return finish(DrainResult::discarded, RONMODBASE_OVERFLOW_DIAG_APPEND_REFUSED);
    }
    if (cursor == order.recipients_.size())
        queue_.pop_front();
    else
        order.next_ = cursor;
    return finish(DrainResult::appended, RONMODBASE_OVERFLOW_DIAG_APPENDED);
}

void Queue::reset() noexcept {
    queue_.clear();
    ++revision_;
    last_drain_epoch_ = {};
}

}

