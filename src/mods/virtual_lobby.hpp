#pragma once
#include "virtual_rules.hpp"
#include "package_set.hpp"
#include "lobby_fingerprint.hpp"

namespace rf::mod_settings {
inline constexpr char virtual_lobby_export[] = "RoNModBaseVirtualLobbyV1";

struct VirtualLobbyPlan {
    std::string digest;
    std::string bind(std::string_view session) const;
    // A matching plan proves neither the late parser result nor a safe abort.
    bool blocked() const noexcept { return !digest.empty(); }
    mods::lobby_fingerprint::Status gate(mods::lobby_fingerprint::Status status) const noexcept;
};

VirtualLobbyPlan plan_virtual_lobby(std::span<const VirtualRules> snapshot,
                                    std::span<const mods::ActivePackage> active,
                                    std::string_view language);
}
