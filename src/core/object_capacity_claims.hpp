#pragma once
#include <RoNFixes/object_capacity.h>
#include <algorithm>
#include <optional>
#include <string>
#include <string_view>

namespace rf::object_capacity {
inline bool valid_profile(const RONModBaseObjectCapacityProfileV1& profile) noexcept {
    return profile.units_per_player >= 2000 && profile.units_per_player <= 31000 &&
        profile.buildings_per_player >= 1000 &&
        profile.buildings_per_player <= 32000 - profile.units_per_player;
}

class Claims {
public:
    const std::optional<RONModBaseObjectCapacityProfileV1>& effective() const noexcept { return effective_; }
    template<class Reserve>
    std::uint32_t request(std::string_view owner, const RONModBaseObjectCapacityProfileV1& profile,
        RONModBaseObjectCapacityClaimV1* claim, bool providers_ready, Reserve reserve) {
        if (claim) *claim = {};
        if (!valid_profile(profile) || owner.empty()) return RONMODBASE_HOOK_GROUP_REFUSED;
        if (!providers_ready) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
        if (!effective_) {
            // Allocate the owner before reserving hooks; committing the claim cannot throw.
            std::string first_owner(owner);
            const auto result = reserve(claim ? &claim->hook_conflict : nullptr);
            if (result != RONMODBASE_HOOK_GROUP_OK) {
                if (claim && result == RONMODBASE_HOOK_GROUP_CONFLICT)
                    std::copy_n(claim->hook_conflict.owner.owner, sizeof(claim->owner) - 1, claim->owner);
                return result;
            }
            effective_ = profile;
            owner_ = std::move(first_owner);
        }
        if (claim) {
            claim->effective = *effective_;
            owner_.copy(claim->owner, sizeof(claim->owner) - 1);
        }
        return effective_->units_per_player == profile.units_per_player &&
            effective_->buildings_per_player == profile.buildings_per_player
            ? RONMODBASE_HOOK_GROUP_OK : RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    std::string fingerprint() const {
        if (!effective_) return {};
        return "engine:object_capacity=v1/" + std::to_string(effective_->units_per_player) + "/" +
            std::to_string(effective_->buildings_per_player) + "\n";
    }
private:
    std::optional<RONModBaseObjectCapacityProfileV1> effective_;
    std::string owner_;
};
}
