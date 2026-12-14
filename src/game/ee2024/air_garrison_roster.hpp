#pragma once

#include "hooks/manager.hpp"
#include "hooks/preserve_thread_state.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>

namespace rf::air_garrison_roster {
inline constexpr std::uint32_t next_occupant = 0x3fb64c;
inline constexpr std::uint32_t mana_rva = 0x209a50;
inline constexpr std::uint32_t click_operand = 0xa863e0;
inline constexpr int air = 2;

inline std::uintptr_t image;
inline std::uint32_t fallback_type;
inline void* original_refresh;
inline void* original_click;

struct Counts {
    Counts();
    ~Counts();
    Counts(const Counts&) = delete;
    Counts& operator=(const Counts&) = delete;

    std::array<int, 2> fuel{};
    Counts* previous{};
};

inline thread_local Counts* refresh_counts;
inline Counts::Counts() : previous(refresh_counts) { refresh_counts = this; }
inline Counts::~Counts() { refresh_counts = previous; }

template<class T>
T read(std::uintptr_t address) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

template<class T>
void write(std::uintptr_t address, T value) noexcept {
    std::memcpy(reinterpret_cast<void*>(address), &value, sizeof(value));
}

inline void __fastcall refresh(void* panel, void*) {
    Counts state;
    using Native = void(__thiscall*)(void*);
    reinterpret_cast<Native>(original_refresh)(panel);
}

inline void before_classification(safetyhook::Context& context) noexcept {
    const auto unit = read<std::uintptr_t>(context.edi);
    const auto type = unit ? read<std::uintptr_t>(unit + 0x18) : 0;
    if (type && read<int>(type + 0x218) == air) {
        if (!refresh_counts || !fallback_type || read<std::uint32_t>(type + 4) != fallback_type) return;

        // Native fuel columns compare clamped remaining mana with full mana.
        const PreserveThreadState preserve;
        using Mana = int(__thiscall*)(const void*);
        const auto capacity = reinterpret_cast<Mana>(image + mana_rva)(reinterpret_cast<const void*>(unit));
        const auto burn = read<std::int16_t>(unit + 0x96);
        const auto remaining = std::max<std::int64_t>(0, static_cast<std::int64_t>(capacity) - burn);
        ++refresh_counts->fuel[remaining != capacity];
    }
    // No outgoing arguments have been pushed. The common loop step uses
    // the owner stride in ESI and the restored panel in EDI.
    context.esi = read<std::uintptr_t>(context.esp + 0x1c);
    context.edi = read<std::uintptr_t>(context.esp + 8);
    context.eip = image + next_occupant;
}

inline void after_classification(safetyhook::Context& context) noexcept {
    const auto stack = context.esp;
    if (refresh_counts && !read<int>(stack + 0x60) && !read<int>(stack + 0x64) &&
        (refresh_counts->fuel[0] || refresh_counts->fuel[1])) {
        write(stack + 0x4c, fallback_type);
        write(stack + 0x60, refresh_counts->fuel[0]);
        write(stack + 0x64, refresh_counts->fuel[1]);
    }

    bool any = false;
    for (unsigned fuel = 0; fuel < 2; ++fuel) {
        const auto offset = sizeof(int) * fuel;
        const auto visible = read<int>(stack + 0x50 + offset) != 0 ||
            read<int>(stack + 0x58 + offset) != 0 || read<int>(stack + 0x60 + offset) != 0;
        write(context.edi + 0x498 + offset, static_cast<int>(visible));
        any |= visible;
    }
    context.esi = any; // The original uses ESI as a boolean before creating buttons.
}

inline void __fastcall click(void* panel, void*, void* button) {
    if (button && fallback_type &&
        read<std::uint32_t>(reinterpret_cast<std::uintptr_t>(button) + 0x370) == fallback_type)
        return;

    using Native = void(__thiscall*)(void*, void*);
    reinterpret_cast<Native>(original_click)(panel, button);
}

inline std::array<HookRequest, 3> filter_plans() {
    return {{
        {"air_garrison_classify", 0x3fb5af, {0x8b,0x37,0x8b,0xce,0xe8,0x98,0xe4,0xe0,0xff},
         HookKind::mid_hook, reinterpret_cast<void*>(before_classification), nullptr, "air_garrison_roster", "ronmodbase"},
        {"air_garrison_count", 0x3fb66d, {0x83,0x7c,0x24,0x60,0x00,0x75,0x0b},
         HookKind::mid_hook, reinterpret_cast<void*>(after_classification), nullptr, "air_garrison_roster", "ronmodbase"},
        {"air_garrison_advance", next_occupant, {0x8b,0x4c,0x24,0x10},
         HookKind::guard, nullptr, nullptr, "air_garrison_roster", "ronmodbase"}
    }};
}

inline std::array<HookRequest, 2> fallback_plans(std::uintptr_t base) {
    std::vector<std::uint8_t> click_bytes{0x55,0x8b,0xec,0xf6,0x05,0,0,0,0,0x01};
    const auto operand = base + click_operand;
    std::memcpy(click_bytes.data() + 5, &operand, sizeof(operand));
    return {{
        {"air_garrison_refresh", 0x3fb320, {0x55,0x8b,0xec,0x83,0xe4,0xf0}, HookKind::inline_hook,
         reinterpret_cast<void*>(refresh), &original_refresh, "air_garrison_roster", "ronmodbase"},
        {"air_garrison_click", 0x3fb080, std::move(click_bytes), HookKind::inline_hook,
         reinterpret_cast<void*>(click), &original_click, "air_garrison_roster", "ronmodbase"}
    }};
}
}
