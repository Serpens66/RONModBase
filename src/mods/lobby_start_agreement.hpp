#pragma once

#include "lobby_fingerprint.hpp"

namespace rf::mods::lobby_start_agreement {

inline constexpr char proposal_key[] = "ronfixes_proposal_v1";
inline constexpr char vote_key[] = "ronfixes_ready_v1";

struct Vote {
    std::string id;
    std::optional<std::string> value;
};

struct Result {
    lobby_fingerprint::Status status{lobby_fingerprint::Status::unknown};
    std::optional<std::string> propose;
    std::optional<std::string> vote;
};

class Agreement {
    std::string lobby_;
    std::string owner_;
    std::string local_;
    std::vector<std::string> required_;
    std::string binding_;
    std::string authored_;
    std::string observed_;
    std::set<std::string, std::less<>> retired_;

    void retire();

public:
    // The fingerprint result, proposal and votes must come from the same
    // current lobby cache. Only the owner can initiate. Keep request_start
    // true while that start attempt is active. The owner proceeds after
    // every required peer acknowledged the committed readback.
    Result poll(const lobby_fingerprint::View& view,
                const lobby_fingerprint::ExchangeResult& fingerprints,
                std::span<const std::string> required,
                const std::optional<std::string>& owner_proposal,
                std::span<const Vote> votes,
                bool request_start,
                const std::function<std::string()>& make_nonce);
    void invalidate();
    void reset() noexcept;
};

}
