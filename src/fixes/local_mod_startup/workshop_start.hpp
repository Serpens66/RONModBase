#pragma once

#include <array>
#include <cstdint>
#include <cstring>

namespace rf::local_mod_startup {
inline bool workshop_entry_matches(const void* entry, std::uint32_t image) noexcept {
    // The second push contains a loader-relocated exception handler.
    std::array<unsigned char,10> expected{0x55,0x8b,0xec,0x6a,0xff,0x68};
    const std::uint32_t handler = image + 0x680768;
    std::memcpy(expected.data() + 6, &handler, sizeof handler);
    return std::memcmp(entry, expected.data(), expected.size()) == 0;
}

// Both entry points are on the menu thread. Claim before the modal Workshop dialog pumps events.
class WorkshopStart {
    bool claimed = false;
public:
    bool claim_direct(unsigned game_type, bool target_matches) noexcept {
        if (game_type != 5 || !target_matches || claimed) return false;
        claimed = true;
        return true;
    }
    bool claim_menu() noexcept {
        if (claimed) return false;
        claimed = true;
        return true;
    }
};
}
