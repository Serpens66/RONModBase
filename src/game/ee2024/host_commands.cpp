#include "host_commands.hpp"

#include "command_framing.hpp"
#include "selection_call.hpp"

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
constexpr int data_offset = 0x12;
constexpr int data_capacity = 512;
constexpr int size_offset = 0x10;
constexpr int seat_offset = 4;
constexpr std::uint64_t abandon_package = std::uint64_t{1} << 32;

std::uintptr_t native_dispatch;
std::uintptr_t game_slot;
std::uintptr_t resume_decode;
std::uintptr_t subtract_size;
std::uintptr_t finish_package;
std::vector<Registration> registrations;

struct PendingFrame {
    std::uintptr_t reader_frame{};
    std::uintptr_t package{};
    const std::uint8_t* payload{};
    unsigned length{};
    Context context{};
    const Registration* handler{};
};
thread_local std::vector<PendingFrame> pending;
thread_local std::optional<std::bitset<65536>> replay_schemas;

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
    if (remaining <= 0 || remaining > data_capacity || cursor < start ||
        cursor - start > static_cast<unsigned>(data_capacity - remaining))
        return abort_decode(package);

    const std::span bytes{payload, static_cast<std::size_t>(remaining)};
    if (bytes.front() != opcode) {
        if (!command_framing::stock_record_size(bytes))
            return abort_decode(package);
        using Dispatch = int (__thiscall *)(std::uintptr_t, const std::uint8_t*);
        const auto result = reinterpret_cast<Dispatch>(native_dispatch)(package, payload);
        // A nested native package may take its early exit before it advances.
        discard_finished_frames(reader_frame);
        return static_cast<std::uint32_t>(result);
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
    if (found == registrations.end() || (found->replay.execute && !replay_schemas) || !found->validates(record->body))
        return abort_decode(package);
    const auto length = static_cast<unsigned>(record->size());
    try {
        pending.push_back({reader_frame, package, payload, length, context, &*found});
    } catch (const std::bad_alloc&) {
        return abort_decode(package);
    }
    return length;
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
        padding < 0 || padding > 2 || consumed + padding > remaining ||
        !frame.handler->execute(frame.context, {payload + header_size, frame.length - header_size})) {
        abort_decode(package);
        return 1;
    }
    return 0;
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

void begin_replay(std::span<const Schema> required) noexcept {
    auto& schemas = replay_schemas.emplace();
    for (const auto& entry : required)
        schemas.set(schema_index(entry.kind, entry.version));
}

void end_replay() noexcept { replay_schemas.reset(); }

bool Registration::has_handler() const noexcept { return handler || replay.execute; }
bool Registration::has_validator() const noexcept { return validate_body || replay.validate; }

bool Registration::validates(std::span<const std::uint8_t> body) const noexcept {
    if (validate_body) return validate_body(body);
    if (!replay.validate) return !replay.execute;
    try {
        return replay.validate(replay.context, body.data(), static_cast<std::uint32_t>(body.size())) != 0;
    } catch (...) {
        return false;
    }
}

bool Registration::execute(const Context& context, std::span<const std::uint8_t> body) const noexcept {
    if (handler) return handler(context, body);
    try {
        return replay.execute(replay.context, context.stamp, context.seat,
                              body.data(), static_cast<std::uint32_t>(body.size())) != 0;
    } catch (...) {
        return false;
    }
}

void configure(std::span<const Registration> handlers) {
    std::vector<Registration> accepted;
    for (const auto& entry : handlers) {
        if (!entry.kind || !entry.version || !entry.has_handler() || (entry.replay.execute && !entry.replay.validate) ||
            std::any_of(accepted.begin(), accepted.end(), [&](const Registration& other) {
                return other.kind == entry.kind && other.version == entry.version;
            }))
            throw std::invalid_argument("Invalid or duplicate host command registration");
        accepted.push_back(entry);
    }

    registrations = std::move(accepted);
}

std::array<HookRequest, 4> plans(std::uintptr_t base, std::span<const Registration> handlers) {
    configure(handlers);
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
