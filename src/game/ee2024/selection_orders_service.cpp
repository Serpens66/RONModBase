#include "selection_orders_service.hpp"

#include "command_outbox.hpp"
#include "group_append.hpp"
#include "map_target_input.hpp"
#include "selection_build_capture.hpp"
#include "host_commands.hpp"
#include "object_lifetimes.hpp"
#include "selection_call.hpp"
#include "selection_order_capture.hpp"
#include "selection_orders.hpp"
#include "selection_render.hpp"
#include "hooks/simulation.hpp"

#include <array>
#include <cstring>
#include <iterator>
#include <limits>
#include <span>
#include <utility>

namespace rf::selection_orders_service {
namespace {

constexpr std::uintptr_t process_turn_rva = 0x53ef10;
constexpr int maximum_order_bytes = 26;

std::uintptr_t image;
Dispatch* dispatch{};
selection_orders::Queue queue;
std::array<selection_orders::Recipient, selection_overflow::maximum_supported_extra> recipients;

int append_order(selection_order_capture::Append, void* package, const std::uint8_t* payload,
                 std::int16_t size, std::uintptr_t group, std::uint32_t) noexcept {
    map_target_input::observe_group(package, reinterpret_cast<const void*>(group));
    if (map_target_input::capture_command(package, payload, size)) return 1;
    if (!payload || size <= 0 || size > maximum_order_bytes)
        return group_append::append_command_original(image, package, payload, size);

    const auto count = selection_overflow::snapshot(group, recipients);
    const std::span<const selection_orders::Recipient> extras{recipients.data(), count};
    const std::span<const std::uint8_t> body{payload, static_cast<std::size_t>(size)};
    if (dispatch && dispatch->capture(image, reinterpret_cast<std::uintptr_t>(package), group, body, extras)) {
        if (!extras.empty()) {
            auto& trace = selection_orders::diagnostics();
            const auto generation = extras.front().world_generation;
            trace.prepare = {++trace.prepare_calls, generation, generation, 0, 0, -1, -1};
            trace.prepare.reason = RONMODBASE_OVERFLOW_DIAG_CONSUMED;
            trace.prepare.opcode = body.front();
            trace.prepare.offered = static_cast<std::uint32_t>(extras.size());
        }
        return 1;
    }

    const auto generation = selection_overflow::world_generation();
    auto pending = queue.prepare_append(image, reinterpret_cast<std::uintptr_t>(package), group,
        body, extras, generation);
    const auto result = group_append::append_command_original(image, package, payload, size);
    if (pending)
        queue.commit_append(std::move(*pending), result != 0, selection_overflow::world_generation());
    return result;
}

void seal(std::uintptr_t package) noexcept {
    queue.seal_builds(image, package, selection_overflow::world_generation());
}

std::uint64_t begin(std::uintptr_t package, const std::uint8_t* payload) noexcept {
    return queue.begin_build(image, package, payload, selection_overflow::world_generation());
}

void placed(std::uint64_t ticket, int index, int owner, int queue_pos) noexcept {
    queue.placed_build(ticket, index, owner, queue_pos, selection_overflow::world_generation());
}

void end(std::uint64_t ticket) noexcept { queue.end_build(ticket); }

void finish(std::uintptr_t package) noexcept {
    queue.finish_build_package(image, package, selection_overflow::world_generation());
}

struct SendScope {
    std::uintptr_t base;
    command_outbox::LocalSession session;
    host_commands::NativeOrderAgreement agreement;
    std::uint64_t revision, token;
    std::int32_t frame;
    bool sending{};
    bool done{};
};
thread_local SendScope* active_sender{};
thread_local bool capturing_order{};
thread_local std::uint64_t last_token{};

bool send_scope_open(const SendScope& scope) noexcept {
    const auto world = SimulationDispatch::command_world(scope.base);
    return world.frame == scope.frame && reinterpret_cast<std::uintptr_t>(world.game) == scope.session.game &&
        reinterpret_cast<std::uintptr_t>(world.world) == scope.session.world &&
        object_lifetimes::live_state().revision() == scope.revision &&
        command_outbox::local_session(scope.base) == scope.session &&
        host_commands::native_order_agreement(scope.base, scope.session.game) == scope.agreement;
}

std::optional<selection_orders::GroupOrderIdentity> verify_identity(
    const RONModBaseNativeOrderIdentityV1& id) noexcept {
    if (id.reserved || id.owner >= 10 || id.slot > 0x7fff || id.uid > 0xffff || !id.generation) return {};
    return selection_orders::GroupOrderIdentity{static_cast<std::uint16_t>(id.slot),
        static_cast<std::uint8_t>(id.owner), static_cast<std::uint16_t>(id.uid), id.generation};
}

std::uint32_t __stdcall submit_native_order(std::uint64_t token, const RONModBaseNativeOrderIdentityV1* members,
    std::uint32_t count, const std::uint8_t* payload, std::uint32_t size,
    const RONModBaseNativeOrderIdentityV1* target, std::uint32_t* consumed) noexcept {
    if (!consumed) return RONMODBASE_NATIVE_GROUP_ORDER_REFUSED;
    *consumed = 0;
    auto* scope = active_sender;
    if (!scope || scope->token != token || !send_scope_open(*scope)) return RONMODBASE_NATIVE_GROUP_ORDER_CLOSED;
    if (scope->done || scope->sending) return RONMODBASE_NATIVE_GROUP_ORDER_WAITING;
    std::array<selection_orders::GroupOrderIdentity, command_outbox::group_capacity> identities{};
    if (!members || !count || count > identities.size() || !payload || !size || size > maximum_order_bytes)
        return RONMODBASE_NATIVE_GROUP_ORDER_REFUSED;

    for (std::size_t n = 0; n < count; ++n) {
        const auto verified = verify_identity(members[n]);
        if (!verified || verified->owner != scope->session.owner) return RONMODBASE_NATIVE_GROUP_ORDER_REFUSED;
        identities[n] = *verified;
    }
    const auto target_identity = target ? verify_identity(*target) : std::nullopt;
    if (target && !target_identity) return RONMODBASE_NATIVE_GROUP_ORDER_REFUSED;

    scope->sending = true;
    const auto receipt = selection_orders::append_planned_batch(scope->base, scope->session,
        object_lifetimes::live_state(), scope->revision, std::span(identities).first(count),
        {payload, size}, target_identity);
    scope->sending = false;
    using Result = selection_orders::GroupOrderResult;
    scope->done = receipt.result == Result::appended || receipt.result == Result::appended_before_close ||
        receipt.result == Result::closed;
    *consumed = static_cast<std::uint32_t>(receipt.consumed);
    return static_cast<std::uint32_t>(receipt.result);
}

void before_native_turn() noexcept {
    queue.drain(image, selection_overflow::world_generation(), selection_overflow::is_live);
    // These calls use the fixed native manager. The incoming ECX may contain a timer intermediate.
    host_commands::drain_outbox();
    host_commands::drain_host_virtual_address_space();
    if (dispatch) dispatch->before_turn(image);
}

int native_turn(void* incoming_ecx) {
    using Original = int (__thiscall *)(void*);
    return reinterpret_cast<Original>(image + process_turn_rva)(incoming_ecx);
}

struct SoloTurnSession {
    command_outbox::LocalSession session;
    std::uint32_t mode_flags;
    std::uint32_t reason;
};

SoloTurnSession solo_turn_session() noexcept {
    const auto session = command_outbox::local_session(image);
    const auto game = session.game ? session.game :
        reinterpret_cast<std::uintptr_t>(SimulationDispatch::command_world(image).game);
    if (!game) return {session, 0, RONMODBASE_OVERFLOW_DIAG_SESSION};
    const auto low = *reinterpret_cast<const std::uint8_t*>(game + 0x820);
    const auto high = *reinterpret_cast<const std::uint8_t*>(game + 0x821);
    const auto flags = static_cast<std::uint32_t>(low) | (static_cast<std::uint32_t>(high) << 8);
    if (!session.game) return {session, flags, RONMODBASE_OVERFLOW_DIAG_SESSION};
    if (low & 4) return {session, flags, RONMODBASE_OVERFLOW_DIAG_SOLO_NETWORK};
    if (high & 0x20) return {session, flags, RONMODBASE_OVERFLOW_DIAG_SOLO_STOPPING};
    if (!host_commands::native_order_agreement(image, session.game))
        return {session, flags, RONMODBASE_OVERFLOW_DIAG_SOLO_AGREEMENT};
    return {session, flags, RONMODBASE_OVERFLOW_DIAG_SOLO_OPEN};
}

int __fastcall process_turn_multi(void* incoming_ecx, void*) {
    before_native_turn();
    return native_turn(incoming_ecx);
}

int __fastcall process_turn_solo(void* incoming_ecx, void*) {
    before_native_turn();
    const auto session = solo_turn_session();
    const auto generation = selection_overflow::world_generation();
    const auto revision = object_lifetimes::live_state().revision();
    const auto result = native_turn(incoming_ecx);

    // Normal Solo consumes the current package before the caller queues its next camera record.
    // Recheck the session after native execution and again after the first queued writer.
    auto& trace = selection_orders::diagnostics();
    const auto read_window = [&] {
        RONModBaseSelectionOverflowStageV1 stage{trace.prepare.order, generation, generation,
            revision, revision, -1, -1};
        stage.reason = session.reason;
        stage.mode_flags = session.mode_flags;
        if (session.reason != RONMODBASE_OVERFLOW_DIAG_SOLO_OPEN) return stage;

        const auto current = solo_turn_session();
        stage.reason = current.reason;
        stage.mode_flags = current.mode_flags;
        if (current.reason != RONMODBASE_OVERFLOW_DIAG_SOLO_OPEN) return stage;
        if (current.session != session.session) {
            stage.reason = RONMODBASE_OVERFLOW_DIAG_SESSION;
            return stage;
        }
        stage.world_generation = selection_overflow::world_generation();
        if (stage.world_generation != generation) {
            stage.reason = RONMODBASE_OVERFLOW_DIAG_SOLO_WORLD;
            return stage;
        }
        stage.lifetime_revision = object_lifetimes::live_state().revision();
        if (stage.lifetime_revision != revision) {
            stage.reason = RONMODBASE_OVERFLOW_DIAG_SOLO_LIFETIME;
            return stage;
        }
        stage.frame = SimulationDispatch::command_world(image).frame;
        const auto count = image + command_outbox::package_rva + command_outbox::count_offset;
        std::int16_t package_size{};
        std::memcpy(&package_size, reinterpret_cast<const void*>(count), sizeof(package_size));
        stage.package_size = package_size;
        return stage;
    };
    trace.solo_window = read_window();
    if (trace.solo_window.reason == RONMODBASE_OVERFLOW_DIAG_SOLO_OPEN) {
        queue.drain(image, generation, selection_overflow::is_live, selection_orders::DrainWindow::after_turn);
        const auto after_queue = read_window();
        if (after_queue.reason == RONMODBASE_OVERFLOW_DIAG_SOLO_OPEN) {
            host_commands::drain_outbox();
            host_commands::drain_host_virtual_address_space();
        } else trace.solo_window = after_queue;
    }
    return result;
}

}

std::uint32_t read_diagnostics(RONModBaseSelectionOverflowDiagnosticsV1* snapshot, std::uint32_t size) noexcept {
    if (!snapshot || size != sizeof(*snapshot)) return RONMODBASE_HOOK_GROUP_REFUSED;
    bool admitted = active_sender || capturing_order;
    for (int seat = 0; !admitted && seat < 8; ++seat)
        admitted = SimulationDispatch::read_player_owner(seat) >= 0;
    if (!admitted) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    *snapshot = selection_orders::diagnostics();
    return RONMODBASE_HOOK_GROUP_OK;
}

Dispatch::~Dispatch() {
    if (dispatch == this) dispatch = nullptr;
}

void Dispatch::attach() noexcept {
    if (!listeners_.empty() || !captures_.empty()) dispatch = this;
}

void Dispatch::before_turn(std::uintptr_t base) noexcept {
    if (active_sender || capturing_order || listeners_.empty()) return;
    const auto session = command_outbox::local_session(base);
    const auto& lifetimes = object_lifetimes::live_state();
    if (!session.game || !lifetimes.active()) return;
    const auto world = SimulationDispatch::command_world(base);
    if (reinterpret_cast<std::uintptr_t>(world.game) != session.game ||
        reinterpret_cast<std::uintptr_t>(world.world) != session.world) return;
    const auto revision = lifetimes.revision();
    if (revision == last_revision_ && last_game_ == session.game && last_world_ == session.world &&
        last_owner_ == session.owner && last_seat_ == session.seat && last_frame_ == world.frame) return;
    const auto agreement = host_commands::native_order_agreement(base, session.game);
    if (!agreement) return;
    last_revision_ = revision;
    last_game_ = session.game;
    last_world_ = session.world;
    last_owner_ = session.owner;
    last_seat_ = session.seat;
    last_frame_ = world.frame;

    SendScope scope{base, session, *agreement, revision, 0, world.frame};
    active_sender = &scope;
    const LocalSelectionScope local_selection(base);
    for (const auto& listener : listeners_) {
        if (!send_scope_open(scope) || last_token == std::numeric_limits<std::uint64_t>::max()) break;
        scope.token = ++last_token;
        const RONModBaseNativeGroupOrderTurnV1 event{sizeof(event), world.frame, static_cast<std::uint32_t>(session.owner),
            0, revision, scope.token, submit_native_order};
        try { listener.turn(listener.context, &event); }
        catch (...) {}
    }
    active_sender = nullptr;
}

bool Dispatch::capture(std::uintptr_t base, std::uintptr_t package, std::uintptr_t group,
    std::span<const std::uint8_t> body, std::span<const selection_overflow::Member> extras) noexcept {
    if (captures_.empty() || active_sender || capturing_order || package != base + command_outbox::package_rva)
        return false;
    const auto session = command_outbox::local_session(base);
    const auto& lifetimes = object_lifetimes::live_state();
    if (!session.game || !lifetimes.active()) return false;
    const auto world = SimulationDispatch::command_world(base);
    if (reinterpret_cast<std::uintptr_t>(world.game) != session.game ||
        reinterpret_cast<std::uintptr_t>(world.world) != session.world) return false;
    const auto agreement = host_commands::native_order_agreement(base, session.game);
    if (!agreement) return false;

    const SendScope scope{base, session, *agreement, lifetimes.revision(), 0, world.frame};
    struct CaptureGuard {
        CaptureGuard() noexcept { capturing_order = true; }
        ~CaptureGuard() { capturing_order = false; }
    } guard;
    const LocalSelectionScope local_selection(base);
    thread_local std::array<RONModBaseNativeOrderIdentityV1,
        command_outbox::group_capacity + selection_overflow::maximum_supported_extra> captured;
    std::optional<selection_orders::GroupOrderCapture> snapshot;
    for (const auto& listener : captures_) {
        if (!send_scope_open(scope)) return false;
        try {
            if (!listener.armed(listener.context)) continue;
            if (!snapshot) snapshot = selection_orders::capture_planned_order(
                base, package, group, session, lifetimes, body, extras, captured);
            if (!snapshot || !send_scope_open(scope)) return false;

            const RONModBaseNativeGroupOrderCaptureV1 event{sizeof(event), static_cast<std::uint32_t>(session.owner),
                scope.revision, captured.data(), static_cast<std::uint32_t>(snapshot->count),
                body.data(), static_cast<std::uint32_t>(body.size()), snapshot->target ? &*snapshot->target : nullptr};
            if (listener.capture(listener.context, &event) == RONMODBASE_NATIVE_GROUP_CAPTURE_CONSUME)
                return send_scope_open(scope);
        } catch (...) {}
    }
    return false;
}

std::vector<HookRequest> plans(std::uintptr_t base, unsigned maximum_extra, bool reserve_turn_sites,
    bool reserve_capture_sites, bool reserve_group_append, bool reserve_command_append) {
    if (!base || !maximum_extra)
        return {};
    image = base;
    queue.reset();
    auto requests = selection_overflow::plans(base, maximum_extra);
    const auto collect = [&requests](auto additional) {
        requests.insert(requests.end(), std::make_move_iterator(additional.begin()),
                        std::make_move_iterator(additional.end()));
    };
    collect(selection_render::plans(base, selection_overflow::contains));
    if (reserve_capture_sites) collect(capture_plans(base));
    collect(selection_build_capture::plans(base, {seal, begin, placed, end, finish}));
    // Keep targeted spell choice on the stock path until a named-caster sender is bound.
    if (reserve_turn_sites) collect(outbox_plans(base, reserve_group_append, reserve_command_append));
    return requests;
}

std::vector<HookRequest> capture_plans(std::uintptr_t base) {
    image = base;
    auto calls = selection_order_capture::plans(base, append_order);
    return {std::make_move_iterator(calls.begin()), std::make_move_iterator(calls.end())};
}

std::vector<HookRequest> outbox_plans(std::uintptr_t base, bool reserve_group_append, bool reserve_command_append) {
    auto turns = turn_plans(base);
    std::vector<HookRequest> result(std::make_move_iterator(turns.begin()), std::make_move_iterator(turns.end()));
    result.push_back({"native issue acceptance", command_outbox::check_accept_issue_rva,
        {0x80,0xb9,0x64,0x52,0x01,0x00,0x00,0x74,0x03,0x33,0xc0,0xc3}, HookKind::guard,
        nullptr, nullptr, "command_outbox", "ronmodbase", {}, true});
    if (reserve_command_append) result.push_back(group_append::command_plan());
    if (reserve_group_append) result.push_back(group_append::plan());
    return result;
}

std::array<HookRequest, 2> turn_plans(std::uintptr_t base) {
    image = base;
    using TurnHook = int (__fastcall *)(void*, void*);
    const auto turn = [base](const char* name, unsigned call, TurnHook hook) {
        return HookRequest{name, call, selection_call::bytes(base + call, base + process_turn_rva),
            HookKind::bytes, nullptr, nullptr, "command_outbox", "ronmodbase",
            selection_call::bytes(base + call, reinterpret_cast<std::uintptr_t>(hook))};
    };
    return {turn("command_turn_multi", 0x555636, process_turn_multi),
            turn("command_turn_solo", 0x5557ae, process_turn_solo)};
}

}

extern "C" std::uint32_t __stdcall RoNModBaseReadSelectionOverflowDiagnosticsV1(
    RONModBaseSelectionOverflowDiagnosticsV1* snapshot, std::uint32_t size) noexcept {
    return rf::selection_orders_service::read_diagnostics(snapshot, size);
}
