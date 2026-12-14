#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace rf {

inline constexpr std::size_t game_message_capacity = 128;

inline void show_local_game_message(std::uintptr_t image, const char* message) noexcept {
    const auto* game = *reinterpret_cast<const void* const*>(image + 0x8061e8);
    auto* window = *reinterpret_cast<void* const*>(image + 0x806208);
    if (!game || !window || !*message || strnlen(message, game_message_capacity) == game_message_capacity) return;

    alignas(std::uint32_t) std::array<std::byte, 20> text{};
    using Make = void*(__thiscall*)(void*, const char*);
    using Show = void(__thiscall*)(void*, void*, int, int);
    using Close = void(__thiscall*)(void*);
    reinterpret_cast<Make>(image + 0x61d660)(text.data(), message);
    reinterpret_cast<Show>(image + 0x3e9a50)(window, text.data(), 0, 0);
    reinterpret_cast<Close>(image + 0x61cf40)(text.data());
}

}
