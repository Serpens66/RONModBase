#include "host_commands.hpp"

#include "command_framing.hpp"
#include "command_outbox.hpp"
#include "host_virtual_address_space.hpp"
#include "object_lifetimes.hpp"
#include "selection_call.hpp"
#include "hooks/simulation.hpp"

#include <windows.h>
#include <algorithm>
#include <bitset>
#include <cstring>
#include <new>
#include <stdexcept>
#include <utility>

namespace rf::host_commands {
namespace {

constexpr unsigned dispatch_rva = 0x54a700;
constexpr unsigned dispatch_limit_rva = 0x54a726;
constexpr unsigned decode_call_rva = 0x54c6d4;
constexpr unsigned resume_rva = 0x54c6df;
constexpr unsigned advance_call_rva = 0x54c70f;
constexpr unsigned subtract_size_rva = 0x54c717;
constexpr unsigned finish_rva = 0x54c7c6;
constexpr unsigned game_slot_rva = 0x8061ec;
constexpr unsigned game_flags_offset = 0x820;
constexpr unsigned use_mp_playback_rva = 0xa8ff60 + 0x15264;
constexpr int data_offset = 0x12;
constexpr int data_capacity = 512;
constexpr int size_offset = 0x10;
constexpr int seat_offset = 4;
constexpr std::uint64_t abandon_package = std::uint64_t{1} << 32;

std::uintptr_t image_base;
std::uintptr_t native_dispatch;
std::uintptr_t game_slot;
std::uintptr_t resume_decode;
std::uintptr_t subtract_size;
std::uintptr_t finish_package;
std::vector<Registration> registrations;
multiplayer_fingerprint::ReadReplaySimulation network_simulation;
multiplayer_fingerprint::ReadHostAuthority network_host_authority;
bool live_plugin_commands;
bool virtual_address_space_enabled;
bool extended_decoder = true;

struct SimulationAdmission {
    enum class Mode { solo, multiplayer, replay };

    SimulationDispatch::CommandWorld world;
    Mode mode = Mode::solo;
    NativeOrderAgreement digest{};
    std::uint64_t replay_generation{};

    bool operator==(const SimulationAdmission&) const noexcept = default;
};

struct OutboxSession {
    command_outbox::LocalSession local;
    std::uint64_t lifetime_revision;
    std::array<char, multiplayer_fingerprint::simulation_digest_size> digest;
    SimulationAdmission::Mode mode;

    bool operator==(const OutboxSession&) const noexcept = default;
};

struct OutboxRecord {
    std::size_t length{};
    std::array<std::uint8_t, command_outbox::maximum_host_record> bytes{};
};

struct OutboxEntry {
    Schema schema{};
    OutboxRecord first;
    std::vector<OutboxRecord> remaining;
    std::size_t next{};

    const OutboxRecord& next_record() const noexcept { return next ? remaining[next - 1] : first; }
};

struct Outbox {
    std::optional<OutboxSession> session;
    std::array<OutboxEntry, 16> entries{};
    std::size_t head{};
    std::size_t count{};
    std::int32_t last_frame{-1};
    bool entered_turn{};
    bool draining{};

    void reset(std::optional<OutboxSession> next = std::nullopt) noexcept {
        for (std::size_t index = 0; index < count; ++index) entries[(head + index) % entries.size()] = {};
        session = next;
        head = count = 0;
        last_frame = -1;
    }
};
thread_local Outbox outbox;

struct PendingFrame {
    std::uintptr_t reader_frame{};
    std::uintptr_t package{};
    const std::uint8_t* payload{};
    unsigned length{};
    Context context{};
    const Registration* handler{};
    std::optional<SimulationAdmission> admission;
};
thread_local std::vector<PendingFrame> pending;
thread_local std::optional<std::bitset<65536>> replay_schemas;
thread_local std::uint64_t replay_generation;
thread_local bool verified_replay_archive;

namespace address_space = host_virtual_address_space;
constexpr Schema address_space_schema{address_space::kind, address_space::version};
address_space::State address_space_state;
thread_local std::optional<OutboxSession> address_space_publisher;
thread_local bool address_space_appending;

unsigned schema_index(std::uint8_t kind, std::uint8_t version) noexcept { return unsigned{kind} * 256 + version; }

void discard_finished_frames(std::uintptr_t reader_frame) noexcept {
    // Deeper calls on the x86 game stack have lower frame addresses. A caller
    // resuming here must keep its enclosing readers but can discard completed children.
    std::erase_if(pending, [reader_frame](const PendingFrame& frame) {
        return frame.reader_frame <= reader_frame;
    });
}

template <class T>
T read(std::uintptr_t address) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

std::optional<SimulationAdmission> admit_simulation(Schema schema) noexcept {
    const auto world = SimulationDispatch::command_world(image_base);
    if (!world.game) return std::nullopt;

    SimulationAdmission admission{world};
    if (replay_schemas) {
        if (!(*replay_schemas)[schema_index(schema.kind, schema.version)]) return std::nullopt;
        admission.mode = SimulationAdmission::Mode::replay;
        admission.replay_generation = replay_generation;
        return admission;
    }

    const auto game = reinterpret_cast<std::uintptr_t>(world.game);
    const auto agreement = native_order_agreement(image_base, game);
    if (!agreement) return std::nullopt;
    admission.digest = *agreement;
    if (read<std::uint8_t>(game + game_flags_offset) & 4)
        admission.mode = SimulationAdmission::Mode::multiplayer;
    return admission;
}

std::optional<OutboxSession> outbox_session(Schema schema) noexcept {
    const auto admission = admit_simulation(schema);
    if (!admission || admission->mode == SimulationAdmission::Mode::replay) return std::nullopt;
    const auto local = command_outbox::local_session(image_base);
    const auto revision = object_lifetimes::live_state().revision();
    if (!local.game || local.game != reinterpret_cast<std::uintptr_t>(admission->world.game) ||
        local.world != reinterpret_cast<std::uintptr_t>(admission->world.world) || !revision) return std::nullopt;
    return OutboxSession{local, revision, admission->digest, admission->mode};
}

std::optional<multiplayer_fingerprint::HostAuthority> host_authority(const SimulationAdmission& admission) noexcept {
    const auto game = reinterpret_cast<std::uintptr_t>(admission.world.game);
    multiplayer_fingerprint::HostAuthority role;
    if (network_host_authority && network_host_authority(game, &role) == 1) return role;
    if (admission.mode != SimulationAdmission::Mode::solo) return {};
    const auto local = command_outbox::local_session(image_base);
    if (local.game != game) return {};
    return multiplayer_fingerprint::HostAuthority{local.seat, 1};
}

bool can_publish_address_space(const OutboxSession& session) noexcept {
    const auto admission = admit_simulation(address_space_schema);
    if (!admission || admission->mode == SimulationAdmission::Mode::replay) return false;
    const auto role = host_authority(*admission);
    return role && role->can_publish && role->seat == session.local.seat;
}

std::uint32_t __stdcall validate_address_space(void*, const std::uint8_t* bytes, std::uint32_t size) noexcept {
    return bytes && address_space::decode({bytes, size}).has_value() ? 1u : 0u;
}

std::uint32_t __stdcall apply_address_space(void*, std::uint32_t, std::int32_t seat, std::int32_t,
    const std::uint8_t* bytes, std::uint32_t size) noexcept {
    if (!bytes) return 0;
    const auto sample = address_space::decode({bytes, size});
    const auto admission = admit_simulation(address_space_schema);
    if (!sample || !admission) return 0;
    if (admission->mode == SimulationAdmission::Mode::replay) {
        if (!verified_replay_archive) return 0;
    } else {
        const auto role = host_authority(*admission);
        // The authorized slot is fixed for the run, including ordinary FIFO retransmission.
        if (!role || role->seat != seat) return 1;
    }
    address_space_state.apply(*sample);
    return 1;
}

std::uint32_t __stdcall save_address_space(std::uint8_t* bytes, std::uint32_t size) noexcept {
    if (!bytes || size != address_space::sample_size) return 0;
    const auto encoded = address_space::encode(address_space_state.applied());
    std::ranges::copy(encoded, bytes);
    return 1;
}

std::uint32_t __stdcall validate_saved_address_space(const std::uint8_t* bytes, std::uint32_t size) noexcept {
    return bytes && address_space::decode({bytes, size}, true).has_value() ? 1u : 0u;
}

void __stdcall restore_address_space(const std::uint8_t* bytes, std::uint32_t size) noexcept {
    const auto restored = bytes ? address_space::decode({bytes, size}, true) : std::nullopt;
    address_space_state.restore(restored.value_or(address_space::Sample{}));
    address_space_publisher.reset();
}

std::uint64_t abort_decode(std::uintptr_t package) noexcept {
    const std::int16_t finished = 0;
    std::memcpy(reinterpret_cast<void*>(package + size_offset), &finished, sizeof(finished));
    return abandon_package;
}

std::uint64_t __stdcall decode(std::uintptr_t package, const std::uint8_t* payload,
    std::uintptr_t reader_frame) {
    discard_finished_frames(reader_frame);
    const auto remaining = read<std::int16_t>(package + size_offset);
    const auto start = package + data_offset;
    const auto cursor = reinterpret_cast<std::uintptr_t>(payload);
    const auto dispatch_stock = [&](std::size_t length) {
        const command_feedback::Scope feedback{image_base, package, payload, length};
        using Dispatch = int (__thiscall *)(std::uintptr_t, const std::uint8_t*);
        const auto result = reinterpret_cast<Dispatch>(native_dispatch)(package, payload);
        // A nested native package may take its early exit before it advances.
        discard_finished_frames(reader_frame);
        return static_cast<std::uint64_t>(static_cast<std::uint32_t>(result));
    };
    if (remaining <= 0 || remaining > data_capacity || cursor < start ||
        cursor - start > static_cast<unsigned>(data_capacity - remaining))
        return extended_decoder ? abort_decode(package) : dispatch_stock(0);

    const std::span bytes{payload, static_cast<std::size_t>(remaining)};
    if (!extended_decoder || bytes.front() != opcode) {
        const auto size = command_framing::stock_record_size(bytes);
        if (!size && extended_decoder) return abort_decode(package);
        return dispatch_stock(size);
    }

    const auto record = command_framing::host_record(bytes);
    if (!record)
        return abort_decode(package);

    const Context context{read<std::uint32_t>(package), read<int>(package + seat_offset)};
    if (context.seat < 0 || context.seat >= 8)
        return abort_decode(package);

    const auto [kind, version] = record->schema;
    if (replay_schemas && !(*replay_schemas)[schema_index(kind, version)])
        return abort_decode(package);

    const auto found = std::find_if(registrations.begin(), registrations.end(), [=](const Registration& entry) {
        return entry.kind == kind && entry.version == version;
    });
    if (found == registrations.end() || (found->replay.execute && !replay_schemas))
        return abort_decode(package);
    if (found->simulation.execute && !replay_schemas && !live_plugin_commands)
        return abort_decode(package);
    const auto scoped = found->uses_simulation_scope();
    const auto admission = scoped ? admit_simulation(record->schema) : std::nullopt;
    if ((scoped && !admission) || !found->validates(record->body))
        return abort_decode(package);
    const auto length = static_cast<unsigned>(record->size());
    try {
        pending.push_back({reader_frame, package, payload, length, context, &*found, admission});
    } catch (const std::bad_alloc&) {
        return abort_decode(package);
    }
    return length;
}

bool execute_record(const PendingFrame& frame, std::span<const std::uint8_t> body) noexcept {
    if (!frame.admission) return frame.handler->execute(frame.context, body);
    if (frame.handler->simulation.execute && !replay_schemas && !live_plugin_commands) return false;
    if (frame.admission != admit_simulation({frame.handler->kind, frame.handler->version})) return false;

    struct Command {
        const Registration* handler;
        Context context;
        std::span<const std::uint8_t> body;
    } command{frame.handler, frame.context, body};
    return SimulationDispatch::apply_command(image_base, frame.admission->world, [](void* data, std::int32_t game_frame) noexcept {
        auto& current = *static_cast<Command*>(data);
        current.context.simulation_frame = game_frame;
        return current.handler->execute(current.context, current.body);
    }, &command);
}

int __stdcall apply_frame(std::uintptr_t package, const std::uint8_t* payload, int consumed, int padding,
    std::uintptr_t reader_frame) noexcept {
    const auto found = std::find_if(pending.begin(), pending.end(), [reader_frame](const PendingFrame& frame) {
        return frame.reader_frame == reader_frame;
    });
    if (found == pending.end())
        return 0;
    const auto frame = *found;
    discard_finished_frames(reader_frame);
    const auto remaining = read<std::int16_t>(package + size_offset);
    if (package != frame.package || payload != frame.payload || consumed != static_cast<int>(frame.length) ||
        padding < 0 || padding > 2 || consumed + padding > remaining) {
        abort_decode(package);
        return 1;
    }
    const command_feedback::Scope feedback{image_base, package, payload, frame.length};
    if (execute_record(frame, {payload + header_size, frame.length - header_size})) return 0;
    abort_decode(package);
    return 1;
}

__declspec(naked) void advance_bridge() {
    __asm {
        // Use the padding the native reader just chose. Do not draw another random value.
        pushad
        push ebp
        push ecx
        push edx
        push esi
        push dword ptr [ebp - 0x14]
        call apply_frame
        test eax, eax
        popad
        jnz invalid_frame
        lea eax, [ecx + edx]
        add esi, eax
        lea eax, [edx + ecx]
        jmp dword ptr [subtract_size]
    invalid_frame:
        jmp dword ptr [finish_package]
    }
}

__declspec(naked) void decode_bridge() {
    __asm {
        // The original caller has pushed the payload, with no return address yet.
        push ebp
        push dword ptr [esp + 4]
        push ecx
        call decode
        add esp, 4
        test edx, edx
        jnz invalid_frame
        mov edx, dword ptr [game_slot]
        mov ecx, dword ptr [edx]
        jmp dword ptr [resume_decode]
    invalid_frame:
        // The native exit invalidates the package. Following the pad path could
        // turn a zero remaining length negative and re-enter the native loop.
        jmp dword ptr [finish_package]
    }
}

}

std::size_t encode(std::uint8_t kind, std::uint8_t version, std::span<const std::uint8_t> body,
                   std::span<std::uint8_t> output) noexcept {
    if (!kind || !version || body.size() > data_capacity - header_size || output.size() < header_size + body.size())
        return 0;
    const auto length = header_size + body.size();
    if (!body.empty())
        std::memmove(output.data() + header_size, body.data(), body.size());
    output[0] = opcode;
    output[1] = static_cast<std::uint8_t>(length);
    output[2] = static_cast<std::uint8_t>(length >> 8);
    output[3] = version;
    output[4] = kind;
    return length;
}

std::optional<NativeOrderAgreement> native_order_agreement(std::uintptr_t base, std::uintptr_t game) noexcept {
    if (!base || !game || replay_schemas) return {};
    const auto flags = read<std::uint8_t>(game + game_flags_offset);
    if ((flags & 0x10) || read<std::uint8_t>(base + use_mp_playback_rva)) return {};
    NativeOrderAgreement digest{};
    if ((flags & 4) && (!network_simulation ||
        network_simulation(game, digest.data(), static_cast<std::uint32_t>(digest.size())) != 1)) return {};
    return digest;
}

void bind_network_simulation(multiplayer_fingerprint::ReadReplaySimulation reader) noexcept {
    network_simulation = reader;
}

void bind_host_authority(multiplayer_fingerprint::ReadHostAuthority reader) noexcept {
    network_host_authority = reader;
}

const RONModBaseSimulationCommandV1& host_virtual_address_space_command() noexcept {
    static constexpr RONModBaseSimulationCommandV1 command{sizeof(command), address_space::kind,
        address_space::version, validate_address_space, apply_address_space, nullptr};
    return command;
}

const RONModBaseSimulationStateV1& host_virtual_address_space_checkpoint() noexcept {
    static constexpr RONModBaseSimulationStateV1 checkpoint{sizeof(checkpoint), address_space::version,
        address_space::sample_size, save_address_space, validate_saved_address_space, restore_address_space};
    return checkpoint;
}

void enable_host_virtual_address_space() noexcept { virtual_address_space_enabled = true; }

std::uint32_t read_host_virtual_address_space(RONModBaseHostVirtualAddressSpaceV1* output) noexcept {
    if (!virtual_address_space_enabled || !output || output->size != sizeof(*output) ||
        !image_base || !SimulationDispatch::in_callback(image_base)) return 0;
    if (replay_schemas) {
        if (!verified_replay_archive || !SimulationDispatch::command_world(image_base).game) return 0;
    } else {
        if (!live_plugin_commands) return 0;
        const auto admission = admit_simulation(address_space_schema);
        if (!admission) return 0;
        const auto role = host_authority(*admission);
        if (!role || role->seat < 0) return 0;
    }
    const auto sample = address_space_state.applied();
    *output = {sizeof(*output), sample.status, sample.occupied_mib};
    return 1;
}

void drain_host_virtual_address_space() noexcept {
    if (!virtual_address_space_enabled || !live_plugin_commands || !image_base || address_space_appending) return;
    const auto session = outbox_session(address_space_schema);
    if (!session || !can_publish_address_space(*session)) {
        if (address_space_publisher) address_space_state.clear_publisher();
        address_space_publisher.reset();
        return;
    }
    if (address_space_publisher != session) {
        address_space_state.clear_publisher();
        address_space_publisher = session;
    }
    const auto tick = read<std::uint32_t>(session->local.game + 0x844);
    if (address_space_state.due(tick)) {
        MEMORYSTATUSEX statistics{sizeof(statistics)};
        const auto last_error = GetLastError();
        const auto succeeded = GlobalMemoryStatusEx(&statistics) != FALSE;
        SetLastError(last_error);
        address_space_state.observe(tick, address_space::observation(succeeded, statistics.ullTotalVirtual,
            statistics.ullAvailVirtual));
    }
    const auto sample = address_space_state.pending();
    if (!sample || read<std::int16_t>(image_base + command_outbox::package_rva + command_outbox::count_offset) ||
        !command_outbox::check_accept_issue(image_base)) return;
    const auto body = address_space::encode(*sample);
    std::array<std::uint8_t, header_size + address_space::sample_size> record{};
    if (encode(address_space_schema.kind, address_space_schema.version, body, record) != record.size()) return;
    const auto open = [&] {
        return address_space_publisher == session && outbox_session(address_space_schema) == session &&
            can_publish_address_space(*session);
    };
    address_space_appending = true;
    const auto result = command_outbox::append_host_record(image_base, record, open);
    address_space_appending = false;
    if (result == command_outbox::AppendResult::appended) address_space_state.sent();
}

void enable_live_plugin_commands(bool enabled) noexcept {
    live_plugin_commands = enabled;
    if (!enabled) outbox.reset();
}

void begin_replay(std::span<const Schema> required, bool verified_archive) noexcept {
    ++replay_generation;
    outbox.reset();
    auto& schemas = replay_schemas.emplace();
    verified_replay_archive = verified_archive;
    for (const auto& entry : required)
        schemas.set(schema_index(entry.kind, entry.version));
}

void end_replay() noexcept {
    ++replay_generation;
    replay_schemas.reset();
    verified_replay_archive = false;
}

std::uint32_t __stdcall queue_from_plugin(std::uintptr_t token, const std::uint8_t* body, std::uint32_t length) noexcept {
    if (!live_plugin_commands || !outbox.entered_turn || outbox.draining)
        return RONMODBASE_SIMULATION_SEND_UNAVAILABLE;
    if (!body && length) return RONMODBASE_SIMULATION_SEND_INVALID;
    const CommandBody record{body, length};
    return queue_batch_from_plugin(token, std::span(&record, 1));
}

std::uint32_t queue_batch_from_plugin(std::uintptr_t token, std::span<const CommandBody> bodies) noexcept {
    if (!live_plugin_commands || !outbox.entered_turn || outbox.draining)
        return RONMODBASE_SIMULATION_SEND_UNAVAILABLE;
    if (token > 0xffff || bodies.empty() || bodies.size() > maximum_batch_records)
        return RONMODBASE_SIMULATION_SEND_INVALID;
    const Schema schema{static_cast<std::uint8_t>(token >> 8), static_cast<std::uint8_t>(token)};
    const auto found = std::ranges::find_if(registrations, [&](const auto& entry) {
        return entry.kind == schema.kind && entry.version == schema.version && entry.sender_claimed;
    });
    if (found == registrations.end() || std::ranges::any_of(bodies, [&](CommandBody body) {
            return body.size() > command_outbox::maximum_host_record - header_size || !found->validates(body);
        })) return RONMODBASE_SIMULATION_SEND_INVALID;

    const auto session = outbox_session(schema);
    if (!session) return RONMODBASE_SIMULATION_SEND_UNAVAILABLE;
    if (outbox.session != session) outbox.reset(session);
    if (outbox.count == outbox.entries.size()) return RONMODBASE_SIMULATION_SEND_FULL;

    OutboxEntry entry;
    entry.schema = schema;
    try {
        entry.remaining.resize(bodies.size() - 1);
    } catch (const std::bad_alloc&) {
        return RONMODBASE_SIMULATION_SEND_FULL;
    }

    for (std::size_t index = 0; index < bodies.size(); ++index) {
        auto& record = index ? entry.remaining[index - 1] : entry.first;
        record.length = encode(schema.kind, schema.version, bodies[index], record.bytes);
        if (!record.length) return RONMODBASE_SIMULATION_SEND_INVALID;
    }
    outbox.entries[(outbox.head + outbox.count) % outbox.entries.size()] = std::move(entry);
    ++outbox.count;
    return RONMODBASE_SIMULATION_SEND_QUEUED;
}

bool sender_ready(Schema schema) noexcept {
    if (!live_plugin_commands || !outbox.entered_turn || outbox.draining) return false;
    return std::ranges::any_of(registrations, [&](const auto& entry) {
        return entry.kind == schema.kind && entry.version == schema.version && entry.sender_claimed;
    }) && outbox_session(schema).has_value();
}

void drain_outbox() noexcept {
    if (!image_base || outbox.draining) return;
    outbox.entered_turn = true;
    if (!live_plugin_commands || !outbox.count) return;

    const auto& entry = outbox.entries[outbox.head];
    const auto schema = entry.schema;
    const auto session = outbox_session(schema);
    if (!session || session != outbox.session) {
        outbox.reset();
        return;
    }
    const auto frame = read<std::int32_t>(session->local.game + 0x550);
    if (frame == outbox.last_frame || !command_outbox::check_accept_issue(image_base)) return;

    // The native append may close the session while it still borrows these bytes.
    const auto record = entry.next_record();
    outbox.draining = true;
    const auto open = [&] { return live_plugin_commands && outbox.session == session && session == outbox_session(schema); };
    const auto result = command_outbox::append_host_record(image_base,
        std::span(record.bytes).first(record.length), open);
    outbox.draining = false;
    if (result == command_outbox::AppendResult::waiting && open()) return;
    if (!open()) {
        outbox.reset();
        return;
    }
    outbox.last_frame = frame;
    auto& current = outbox.entries[outbox.head];
    if (result == command_outbox::AppendResult::appended && current.next < current.remaining.size()) {
        ++current.next;
        return;
    }
    current = {};
    outbox.head = (outbox.head + 1) % outbox.entries.size();
    --outbox.count;
}

bool Registration::has_handler() const noexcept { return handler || replay.execute || simulation.execute; }
bool Registration::has_validator() const noexcept { return validate_body || replay.validate || simulation.validate; }

bool Registration::validates(std::span<const std::uint8_t> body) const noexcept {
    if (validate_body) return validate_body(body);
    try {
        const auto size = static_cast<std::uint32_t>(body.size());
        if (simulation.validate) return simulation.validate(simulation.context, body.data(), size) != 0;
        if (!replay.validate) return !replay.execute;
        return replay.validate(replay.context, body.data(), size) != 0;
    } catch (...) {
        return false;
    }
}

bool Registration::execute(const Context& context, std::span<const std::uint8_t> body) const noexcept {
    if (handler) return handler(context, body);
    try {
        const auto size = static_cast<std::uint32_t>(body.size());
        if (simulation.execute)
            return simulation.execute(simulation.context, context.stamp, context.seat, context.simulation_frame,
                                      body.data(), size) != 0;
        return replay.execute(replay.context, context.stamp, context.seat, body.data(), size) != 0;
    } catch (...) {
        return false;
    }
}

void configure(std::span<const Registration> handlers) {
    std::vector<Registration> accepted;
    for (const auto& entry : handlers) {
        if (!entry.kind || !entry.version || !entry.has_handler() || (entry.replay.execute && !entry.replay.validate) ||
            (entry.simulation_scope && !entry.handler) || (entry.simulation.execute && !entry.simulation.validate) ||
            (entry.sender_claimed && !entry.simulation.execute) ||
            std::any_of(accepted.begin(), accepted.end(), [&](const Registration& other) {
                return other.kind == entry.kind && other.version == entry.version;
            }))
            throw std::invalid_argument("Invalid or duplicate host command registration");
        accepted.push_back(entry);
    }

    registrations = std::move(accepted);
}

void require_extended_decoder(bool required) noexcept { extended_decoder = required; }

std::array<HookRequest, 4> plans(std::uintptr_t base, std::span<const Registration> handlers) {
    configure(handlers);
    image_base = base;
    native_dispatch = base + dispatch_rva;
    game_slot = base + game_slot_rva;
    resume_decode = base + resume_rva;
    subtract_size = base + subtract_size_rva;
    finish_package = base + finish_rva;

    auto expected = selection_call::bytes(base + decode_call_rva, native_dispatch);
    expected.insert(expected.end(), {0x8b, 0x0d, 0, 0, 0, 0});
    std::memcpy(expected.data() + 7, &game_slot, sizeof(game_slot));
    auto replacement = selection_call::bytes(base + decode_call_rva, reinterpret_cast<std::uintptr_t>(decode_bridge));
    replacement[0] = 0xe9;
    replacement.resize(expected.size(), 0x90);
    std::vector<std::uint8_t> advance_expected{0x8d,0x04,0x11,0x03,0xf0,0x8d,0x04,0x0a};
    auto advance = selection_call::bytes(base + advance_call_rva, reinterpret_cast<std::uintptr_t>(advance_bridge));
    advance[0] = 0xe9;
    advance.resize(advance_expected.size(), 0x90);
    return {{{"decode_host_command", decode_call_rva, std::move(expected), HookKind::bytes, nullptr, nullptr,
              "host_commands", "ronmodbase", std::move(replacement)},
             {"apply_host_command", advance_call_rva, std::move(advance_expected), HookKind::bytes, nullptr, nullptr,
              "host_commands", "ronmodbase", std::move(advance)},
             {"stock_command_dispatch_entry", dispatch_rva, {0x55,0x8b,0xec,0x64,0xa1,0,0,0,0},
              HookKind::guard, nullptr, nullptr, "host_commands", "ronmodbase"},
             {"stock_command_opcode_limit", dispatch_limit_rva, {0x83,0xf8,0x51,0x0f,0x87,0x27,0x0d,0,0},
              HookKind::guard, nullptr, nullptr, "host_commands", "ronmodbase"}}};
}

}
