#pragma once
#include "hooks/manager.hpp"

#include <array>

namespace rf::selection_order_capture {
using Append = int (__thiscall *)(void* package, const std::uint8_t* payload, std::int16_t size);
using Handler = int (*)(Append original, void* package, const std::uint8_t* payload,
                        std::int16_t size, std::uintptr_t group, std::uint32_t resume_rva) noexcept;
std::array<HookRequest, 31> plans(std::uintptr_t base, Handler handler);
}
