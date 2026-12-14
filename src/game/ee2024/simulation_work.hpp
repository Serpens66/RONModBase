#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace rf::simulation_work {
inline const std::byte* live_game(std::uintptr_t image) noexcept {
    return *reinterpret_cast<const std::byte* const*>(image + 0x8061ec);
}

inline std::int32_t frame(const std::byte* game) noexcept {
    std::int32_t frame = -1;
    if (game) std::memcpy(&frame, game + 0x550, sizeof(frame));
    return frame;
}

inline bool editing(const std::byte* game) noexcept {
    return game && (std::to_integer<unsigned>(game[0x821]) & 8);
}

namespace detail {
struct Admission {
    std::uintptr_t image{};
    const std::byte* game{};
    std::int32_t frame{-1};
};
inline thread_local Admission active;
inline thread_local bool suspended;
}

// A nested native call or callback may temporarily exclude its work from an outer phase.
class Scope {
    detail::Admission enclosing_ = detail::active;
public:
    Scope(std::uintptr_t image = 0, const std::byte* game = nullptr, std::int32_t frame = -1) noexcept {
        detail::active = {image, game, frame};
    }
    ~Scope() { detail::active = enclosing_; }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};

// Reconstruction can pump callbacks that themselves use an admitted call site.
class Suspension {
    const bool enclosing_ = detail::suspended;
public:
    explicit Suspension(bool suspend = true) noexcept { detail::suspended = enclosing_ || suspend; }
    ~Suspension() { detail::suspended = enclosing_; }
    Suspension(const Suspension&) = delete;
    Suspension& operator=(const Suspension&) = delete;
};

inline std::int32_t admitted_frame() noexcept {
    if (detail::suspended) return -1;
    const auto& active = detail::active;
    if (active.frame < 0 || !active.game || live_game(active.image) != active.game || editing(active.game)) return -1;
    return frame(active.game) == active.frame ? active.frame : -1;
}
}
