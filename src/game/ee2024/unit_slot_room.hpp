#pragma once

#include "hooks/manager.hpp"

#include <array>

namespace rf::unit_slot_room {

int slot_end(std::uintptr_t base) noexcept;
std::array<HookRequest, 2> plans(std::uintptr_t base);
std::array<HookRequest, 2> carrier_queue_plans();
std::array<HookRequest, 4> building_queue_plans();
std::array<HookRequest, 3> notification_plans();
void attach_notifications(std::uintptr_t base) noexcept;

}
