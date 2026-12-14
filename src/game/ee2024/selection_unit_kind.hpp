#pragma once

namespace rf::selection_unit_kind {
// Workers and scholars can be selectable without belonging to the military pass.
constexpr bool is_military(int type_id, int category) noexcept {
    return category != 5 && (type_id < 0x32 || type_id > 0x35);
}
}
