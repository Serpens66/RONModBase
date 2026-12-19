#include "automatic_script_hooks.hpp"

#include <cstring>
#include <initializer_list>
#include <vector>

namespace rf::automatic_script_hooks {
namespace {

constexpr std::uintptr_t script_runtime = 0xabeeb0;
constexpr std::uintptr_t short_run_script = 0x3d0e0;
constexpr std::uintptr_t compiled_file_array = 0x88cbb0;
constexpr std::uintptr_t next_lookup_candidate = 0x5c6d0e;
constexpr std::uintptr_t scenario_script_flags = 0x8c21b0;
constexpr std::uintptr_t active_game = 0x8061ec;
constexpr std::size_t native_string_length = 8;
constexpr std::size_t solo_pause_bits = 0x10;
constexpr int script_not_found = 3;

std::uintptr_t image{};
Callbacks active_callbacks{};
void* original_setup{};
void* original_close{};
void* original_initialize{};

struct ExactInvocation {
    const void* name;
    const void* source;
    bool used{};
};

thread_local ExactInvocation* invocation{};
thread_local bool began_paused{};
thread_local bool closing{};
thread_local bool* setup_admitted{};

int __fastcall initialize_game(void* game, void*, int loading, int scenario, int editor) {
    bool admitted = true;
    const auto enclosing = setup_admitted;
    setup_admitted = !loading && !editor ? &admitted : nullptr;
    const auto original = reinterpret_cast<int (__thiscall *)(void*, int, int, int)>(original_initialize);
    const auto status = original(game, loading, scenario, editor);
    setup_admitted = enclosing;
    return admitted ? status : 1;
}

int __fastcall setup_fresh_game(void* setup, void*, int splash, int scenario, int fast_balance_build) {
    const auto original = reinterpret_cast<int (__thiscall *)(void*, int, int, int)>(original_setup);
    const auto status = original(setup, splash, scenario, fast_balance_build);
    const auto& callbacks = active_callbacks;
    if (!status && !fast_balance_build && setup_admitted && callbacks.fresh_setup)
        *setup_admitted = callbacks.fresh_setup(callbacks.owner);
    return status;
}

void __fastcall close_game(void* game, void*, int close_mode) {
    struct Closing {
        bool previous = closing;
        Closing() noexcept { closing = true; }
        ~Closing() { closing = previous; }
    } scope;
    reinterpret_cast<void (__thiscall *)(void*, int)>(original_close)(game, close_mode);
    const auto& callbacks = active_callbacks;
    if (callbacks.closed) callbacks.closed(callbacks.owner);
}

std::uint16_t string_length(std::uintptr_t string) noexcept {
    std::uint16_t length{};
    if (string) std::memcpy(&length, reinterpret_cast<const void*>(string + native_string_length), sizeof(length));
    return length;
}

void resolve_exact_source(safetyhook::Context& context) noexcept {
    // At the sole find_script call in the full VM entry, ECX and EDX hold
    // the requested name and source. Replace only this call's source register.
    if (invocation && !invocation->used && context.ecx == reinterpret_cast<std::uintptr_t>(invocation->name) &&
        string_length(context.edx) == 0) {
        context.edx = reinterpret_cast<std::uintptr_t>(invocation->source);
        invocation->used = true;
    }
}

void skip_host_owned_candidate(safetyhook::Context& context) noexcept {
    const auto& callbacks = active_callbacks;
    if (!callbacks.exclude_from_unqualified_lookup || string_length(context.esi) != 0) return;
    // Both native callers use this loop. EBX is the current valid index and
    // ESI retains the source filter. The native decrement sets the next flags.
    const auto* files = *reinterpret_cast<const void* const* const*>(image + compiled_file_array);
    const auto* file = files[context.ebx];
    if (file && callbacks.exclude_from_unqualified_lookup(callbacks.owner, file))
        context.eip = image + next_lookup_candidate;
}

void dispatch(Phase phase, Position position) noexcept {
    const auto& callbacks = active_callbacks;
    if (!closing && callbacks.dispatch) callbacks.dispatch(callbacks.owner, phase, position);
}

void before_frame(safetyhook::Context&) noexcept {
    dispatch(Phase::simulation, Position::before_game_script);
}

void after_frame(safetyhook::Context&) noexcept {
    dispatch(Phase::simulation, Position::after_game_script);
}

void before_solo_script(safetyhook::Context& context) noexcept {
    // Sample the original TurnControl pause bit before any callback can clear
    // it. Both branches reach after_solo_script, including a vacant game slot.
    began_paused = (*reinterpret_cast<const std::uint8_t*>(context.esi + solo_pause_bits) & 1u) != 0;
    if (began_paused) dispatch(Phase::solo_pause, Position::before_game_script);
}

void after_solo_script(safetyhook::Context&) noexcept {
    const auto paused = began_paused;
    began_paused = false;
    if (paused) dispatch(Phase::solo_pause, Position::after_game_script);
}

std::vector<std::uint8_t> with_address(std::initializer_list<std::uint8_t> opcode,
                                       std::uintptr_t operand, std::initializer_list<std::uint8_t> suffix = {}) {
    std::vector<std::uint8_t> bytes(opcode);
    for (unsigned shift = 0; shift < 32; shift += 8)
        bytes.push_back(static_cast<std::uint8_t>(operand >> shift));
    bytes.insert(bytes.end(), suffix);
    return bytes;
}

}

std::array<HookRequest, 6> plans(std::uintptr_t base) {
    image = base;
    constexpr auto feature = "automatic_game_scripts";
    // The pinned EXE has HIGHLOW relocations at 0x5c6cb1, 0x5557b5 and
    // 0x5557dd. All other guarded spans are relocation-free. The two frame
    // hooks surround SimulationDispatch's existing 0x1920b6 call without
    // owning it. Incoming pause/frame branches target hook entries only.
    return {{
        {"scope automatic BHS lookup", 0x5c44a8, {0xe8, 0xd3, 0x27, 0x00, 0x00}, HookKind::mid_hook,
            reinterpret_cast<void*>(resolve_exact_source), nullptr, feature, "ronmodbase"},
        {"hide additional BHS from unqualified lookup", 0x5c6cb0, with_address({0xa1}, base + compiled_file_array),
            HookKind::mid_hook, reinterpret_cast<void*>(skip_host_owned_candidate), nullptr, feature, "ronmodbase"},
        {"run BHS before frame game script", 0x19209a, {0x66, 0x83, 0xbb, 0x08, 0x05, 0x00, 0x00, 0x00}, HookKind::mid_hook,
            reinterpret_cast<void*>(before_frame), nullptr, feature, "ronmodbase"},
        {"run BHS after frame game script", 0x1920be, {0xf6, 0x83, 0x21, 0x08, 0x00, 0x00, 0x10}, HookKind::mid_hook,
            reinterpret_cast<void*>(after_frame), nullptr, feature, "ronmodbase"},
        {"run BHS before paused solo game script", 0x5557b3, with_address({0xf6, 0x05}, base + scenario_script_flags, {0x80}),
            HookKind::mid_hook, reinterpret_cast<void*>(before_solo_script), nullptr, feature, "ronmodbase"},
        {"run BHS after paused solo game script", 0x5557dc, with_address({0xa1}, base + active_game), HookKind::mid_hook,
            reinterpret_cast<void*>(after_solo_script), nullptr, feature, "ronmodbase"},
    }};
}

void bind(Callbacks callbacks) noexcept {
    active_callbacks = callbacks;
}

std::array<HookRequest, 3> lifecycle_plans(std::uintptr_t base) {
    constexpr auto feature = "automatic_game_scripts";
    return {{
        {"prepare automatic BHS after fresh world setup", 0x1ac190, {0x53,0x8b,0xdc,0x83,0xec,0x08},
            HookKind::inline_hook, reinterpret_cast<void*>(setup_fresh_game), &original_setup, feature, "ronmodbase"},
        {"release automatic BHS after closing the world", 0x194b80, {0x53,0x8b,0xdc,0x83,0xec,0x08},
            HookKind::inline_hook, reinterpret_cast<void*>(close_game), &original_close, feature, "ronmodbase"},
        {"refuse an unbindable automatic BHS session before simulation", 0x18c480,
            with_address({0x55,0x8b,0xec,0x6a,0xff,0x68}, base + 0x683960),
            HookKind::inline_hook, reinterpret_cast<void*>(initialize_game), &original_initialize, feature, "ronmodbase"}
    }};
}

int run_exact(const void* name, const void* source, Invoke invoke) {
    if (!image || !active_callbacks.dispatch || invocation || !name ||
        string_length(reinterpret_cast<std::uintptr_t>(source)) == 0) return script_not_found;
    ExactInvocation requested{name, source};
    struct Scope {
        explicit Scope(ExactInvocation& value) noexcept { invocation = &value; }
        ~Scope() { invocation = nullptr; }
    } scope{requested};
    if (!invoke) invoke = reinterpret_cast<Invoke>(image + short_run_script);
    const auto result = invoke(reinterpret_cast<void*>(image + script_runtime), name, 0);
    return requested.used ? result : script_not_found;
}

}
