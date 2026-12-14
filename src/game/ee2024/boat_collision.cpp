#include "game/ee2024/boat_collision.hpp"

#include <RoNFixes/shared_fixes.h>
#include <cstring>

namespace rf::boat_collision {
namespace {
constexpr char feature[] = "boat_collision_rules";
constexpr std::uintptr_t native_type_is = 0x25f7d0;
std::uintptr_t image;
void* original;
std::span<const Rule> rules;

template<class T>
T read(const void* ptr, std::size_t offset) noexcept {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(ptr) + offset, sizeof(value));
    return value;
}

int __fastcall detect(void* unit, void*, int x, int y, int moving) {
    constexpr int sea = 1;
    const auto* type = unit ? read<const void*>(unit, 0x18) : nullptr;
    if (type && read<int>(type, 0x218) == sea) {
        using Is = int(__thiscall*)(const void*, int, int);
        const auto is = reinterpret_cast<Is>(image + native_type_is);
        for (const auto& rule : rules) {
            if (!is(type, static_cast<int>(rule.type), 0)) continue;
            // Only the initiating unit is filtered. The native candidate
            // list and its collision response still apply to other callers.
            if (rule.behavior == RONMODBASE_BOAT_COLLISION_SKIP) return 0;
            break;
        }
    }
    using Detect = int(__thiscall*)(void*, int, int, int);
    return reinterpret_cast<Detect>(original)(unit, x, y, moving);
}
}

std::array<HookRequest, 2> plans(std::uintptr_t base) {
    image = base;
    return {{
        {"detect_boat_collision", 0x1fa8b0, {0x55,0x8b,0xec,0x83,0xe4,0xf8}, HookKind::inline_hook,
         reinterpret_cast<void*>(detect), &original, feature, "ronmodbase"},
        {"native_boat_type_match", static_cast<std::uint32_t>(native_type_is), {0x55,0x8b,0xec,0x8b,0xd1,0x56},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
    }};
}

void attach(std::span<const Rule> accepted) noexcept { rules = accepted; }
}
