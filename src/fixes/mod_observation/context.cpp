#include "context.hpp"
#include "mods/runtime_observation.hpp"
#include <intrin.h>
#include <exception>
#include <stdexcept>

namespace rf::mod_observation {
namespace {
constexpr std::uintptr_t tutorial_campaign_return_rva = 0x196380;
std::uintptr_t game_base{};

void* original_skilltest{};
void* original_campaign{};
void* original_scenario{};
void* original_editor{};
void* original_unit_balance{};
void* original_playback{};
void* original_gamespy{};
void* original_solo{};

thread_local unsigned context_depth{};
ContextBegin begin_dispatch{};
ContextEnd end_dispatch{};

class DispatchScope {
    bool published_{};
    void* frame_{};
    int uncaught_{};
public:
    DispatchScope(const char* kind, bool allow_nested = false) noexcept {
        const auto last_error = GetLastError();
        if (context_depth++ == 0 || allow_nested)
            published_ = mods::enter_observed_context(kind);
        if (published_ && begin_dispatch) {
            uncaught_ = std::uncaught_exceptions();
            frame_ = begin_dispatch(kind);
        }
        SetLastError(last_error);
    }
    ~DispatchScope() {
        const auto last_error = GetLastError();
        if (frame_)
            end_dispatch(frame_, std::uncaught_exceptions() > uncaught_
                ? RONMODBASE_CONTEXT_CPP_UNWIND : RONMODBASE_CONTEXT_RETURNED);
        --context_depth;
        if (published_) mods::leave_observed_context();
        SetLastError(last_error);
    }
    DispatchScope(const DispatchScope&) = delete;
    DispatchScope& operator=(const DispatchScope&) = delete;
};

template <class Result = void, class... Args>
Result forward(const char* mode, void* original, void* game, Args... args) {
    const DispatchScope scope(mode);
    return reinterpret_cast<Result(__thiscall*)(void*, Args...)>(original)(game, args...);
}

void __fastcall run_skilltest(void* game, void*, const void* scenario) {
    forward("skilltest", original_skilltest, game, scenario);
}

void __fastcall run_campaign(void* game, void*, const void* campaign) {
    // The audited tutorial and campaign branches call this shared method at
    // different sites. Classify them without reading a mutable UI selection.
    const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const auto mode = caller == game_base + tutorial_campaign_return_rva ? "tutorial" : "campaign";
    forward(mode, original_campaign, game, campaign);
}

void __fastcall run_scenario(void* game, void*, int load, int tutorial, int options) {
    forward(tutorial != 0 ? "tutorial" : "scenario", original_scenario, game, load, tutorial, options);
}

void __fastcall run_editor(void* game, void*) {
    forward("editor", original_editor, game);
}

void __fastcall run_unit_balance(void* game, void*) {
    forward("unit-balance", original_unit_balance, game);
}

void __fastcall run_playback(void* game, void*) {
    // Playback may run from within a match, and CTW replays call run_solo.
    // Only the playback entry should change attribution for that interval.
    const DispatchScope scope("replay", true);
    reinterpret_cast<void(__thiscall*)(void*)>(original_playback)(game);
}

int __fastcall run_gamespy(void* game, void*, bool quick_match) {
    return forward<int>("multiplayer", original_gamespy, game, quick_match);
}

void __fastcall run_solo(void* game, void*, int load, int conquest, int initial_result) {
    const char* mode;
    if (conquest != 0) {
        if (initial_result == 4) mode = "replay";
        else if (load != 0 || initial_result == 2) mode = "save.ctw";
        else mode = "campaign.ctw";
    } else {
        mode = load != 0 ? "save.solo" : "quick-battle";
    }
    forward(mode, original_solo, game, load, conquest, initial_result);
}
}

std::vector<HookRequest> context_hooks(const BuildIdentity& identity) {
    if (!is_ee2024(identity)) throw std::runtime_error("Unsupported mod observation context build");
    game_base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const std::vector<std::uint8_t> standard{0x55, 0x8b, 0xec, 0x6a, 0xff};
    const std::vector<std::uint8_t> read_seh{0x55, 0x8b, 0xec, 0x64, 0xa1, 0x00, 0x00, 0x00, 0x00};
    return {
        {"observe_skilltest_dispatch", 0x185cb0, standard, HookKind::inline_hook,
            reinterpret_cast<void*>(run_skilltest), &original_skilltest},
        {"observe_campaign_dispatch", 0x185e90, standard, HookKind::inline_hook,
            reinterpret_cast<void*>(run_campaign), &original_campaign},
        {"observe_scenario_dispatch", 0x1860c0, standard, HookKind::inline_hook,
            reinterpret_cast<void*>(run_scenario), &original_scenario},
        {"observe_editor_dispatch", 0x186440, standard, HookKind::inline_hook,
            reinterpret_cast<void*>(run_editor), &original_editor},
        {"observe_unit_balance_dispatch", 0x186790, standard, HookKind::inline_hook,
            reinterpret_cast<void*>(run_unit_balance), &original_unit_balance},
        {"observe_playback_dispatch", 0x186ea0, read_seh, HookKind::inline_hook,
            reinterpret_cast<void*>(run_playback), &original_playback},
        {"observe_multiplayer_dispatch", 0x187060, read_seh, HookKind::inline_hook,
            reinterpret_cast<void*>(run_gamespy), &original_gamespy},
        {"observe_solo_dispatch", 0x187830, read_seh, HookKind::inline_hook,
            reinterpret_cast<void*>(run_solo), &original_solo},
    };
}

void bind_context_dispatch(ContextBegin begin, ContextEnd end) noexcept {
    begin_dispatch = begin;
    end_dispatch = end;
}

}
