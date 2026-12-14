#include "tooltip_nation.hpp"
#include "tooltip_game.hpp"

#include <cstring>

namespace rf::tooltip_game {
namespace {
constexpr std::uint32_t parse_list = 0x629650;
constexpr std::uint32_t string_characters = 0x61f0a0;
constexpr std::uint32_t helpbox_keyed_layout_call = 0x3b9df7;
constexpr std::uint32_t helpbox_parse_primary = 0x3b9593;
constexpr std::uint32_t say_nation_parse = 0x2efd28;
constexpr std::uint32_t conquest_card_parse = 0x388b30;
constexpr std::uint32_t near_call_size = 5;
std::uintptr_t executable{};

template<typename Value>
Value read(std::uintptr_t address) noexcept {
    Value value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

void parse_native_list(void* list) {
    reinterpret_cast<void(__thiscall*)(void*)>(executable + parse_list)(list);
}

void parse_nation(safetyhook::Context& context, std::uintptr_t native_key, std::uint32_t call) {
    const auto length = read<std::uint16_t>(native_key + 8);
    if (length < 13 || length > 17) return;
    const auto text = reinterpret_cast<const wchar_t*(__thiscall*)(const void*)>(
        executable + string_characters)(reinterpret_cast<const void*>(native_key));
    if (!text) return;
    const std::wstring_view key{text, length};
    if (!nation_slots(key) || !has_values(key)) return;

    // The displaced call has a void thiscall result and no stack arguments.
    // The audited continuations overwrite or ignore its volatile registers and flags.
    with_values(key, true, reinterpret_cast<void*>(context.ecx), parse_native_list);
    context.eip = executable + call + near_call_size;
}

void parse_helpbox(safetyhook::Context& context) {
    const auto caller = read<std::uintptr_t>(context.ebp + 4);
    if (caller != executable + helpbox_keyed_layout_call + near_call_size) return;
    const auto caller_frame = read<std::uintptr_t>(context.ebp);
    // Nation callers load their key into the primary list and pass an empty secondary key.
    parse_nation(context, caller_frame - 0x34, helpbox_parse_primary);
}

void say_nation(safetyhook::Context& context) {
    parse_nation(context, context.ebp - 0x24, say_nation_parse);
}

void conquest_card(safetyhook::Context& context) {
    parse_nation(context, context.ebp - 0x70, conquest_card_parse);
}
}

std::vector<HookRequest> nation_hooks(std::uintptr_t image) {
    executable = image;
    return {
        {"tooltip_nation_helpbox_keyed_layout", helpbox_keyed_layout_call, {0xe8, 0xf4, 0xf6, 0xff, 0xff},
            HookKind::guard},
        {"tooltip_nation_helpbox_primary", helpbox_parse_primary, {0xe8, 0xb8, 0x00, 0x27, 0x00},
            HookKind::mid_hook, reinterpret_cast<void*>(parse_helpbox)},
        {"tooltip_nation_summary", say_nation_parse, {0xe8, 0x23, 0x99, 0x33, 0x00},
            HookKind::mid_hook, reinterpret_cast<void*>(say_nation)},
        {"tooltip_nation_conquest_bonus_card", conquest_card_parse, {0xe8, 0x1b, 0x0b, 0x2a, 0x00},
            HookKind::mid_hook, reinterpret_cast<void*>(conquest_card)},
    };
}
}
