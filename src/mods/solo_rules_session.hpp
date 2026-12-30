#pragma once

namespace rf::mod_settings {
// Borrowed package identities. Dereference only after checking the live game owner.
struct SoloRulesSession {
    const void* selected{};
    const void* active{};
    unsigned routed{}, parsed{};

    void reset() noexcept { *this = {}; }
    void begin_load(const void* package) noexcept {
        // Consume one positive Solo decision. Later reads by the same game still
        // need the file after GameMod::load returns, including Constants::init.
        const bool match = package && selected == package;
        reset();
        if (match) active = package;
    }
    bool owns(const void* current) const noexcept { return active && current == active; }
};
}
