#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rf::mods::lobby_fingerprint {

inline constexpr char property_key[] = "ronfixes_fp_v2";
inline constexpr char installation_key[] = "ronfixes_install_v2";

struct Member {
    std::string id;
    std::optional<std::string> property;
};

struct View {
    std::string lobby;
    std::string owner;
    std::string local;
    std::string scope;
    std::string fingerprint;
    std::vector<Member> members;
};

enum class Status { unknown, pending, mismatch, matched, unconfirmed, incompatible, local_error };
enum class StartRole { host, participant };
enum class StartDecision { proceed, wait, reject };

// Automatic paths retry on a native tick. A stable session gets one bounded
// wait window even when no peer ever publishes a property.
class StartWindow {
    std::optional<std::uint64_t> first_check_;
public:
    StartDecision check(Status status, std::uint64_t now, std::uint64_t budget) noexcept;
    void reset() noexcept { first_check_.reset(); }
};

// Every property change is a separate service request, and the game shares the
// service's request limit. Combine changes and slow down unanswered repeats.
class UpdatePacer {
    std::string roster_, last_;
    std::uint64_t changed_{}, settled_{}, hold_until_{}, retry_at_{}, delay_{};
public:
    // A join arrives in steps (member, connection, native player). The host
    // waits until they settle so that only the final challenge is published.
    void observe_roster(std::string roster, std::uint64_t now);
    // landed: the previously admitted update is visible in the lobby cache.
    bool admit(std::string update, bool landed, std::uint64_t now);
    void idle() noexcept { delay_ = 0; }
    void reset() noexcept { *this = {}; }
};

struct ExchangeResult {
    Status status{Status::unknown};
    std::optional<std::string> desired_property;
    std::vector<std::string> awaiting;
    std::vector<std::string> mismatching;
};

// Only use with a member of the View passed to Exchange::poll.
bool has_current_record(const ExchangeResult& result, std::string_view member) noexcept;

// Project a result from the same view onto the authoritative native participants.
// SDK members outside the actual match do not contribute to the start decision.
Status start_status(const View& view, const ExchangeResult& result,
                    std::span<const std::string> required, StartRole role = StartRole::host) noexcept;

class Exchange {
    struct Binding {
        std::string lobby;
        std::string owner;
        std::string local;
        std::string scope;
        std::vector<std::string> roster;
        bool operator==(const Binding&) const = default;
    };

    std::optional<Binding> binding_;
    std::string local_fingerprint_;
    std::string challenge_;
    std::set<std::string, std::less<>> retired_challenges_;

public:
    // Every property in the view is a readback from the current lobby cache.
    // Supplying a desired local property does not imply it has been published.
    // A matched result applies to this lobby roster. A game adapter must still
    // establish which of its actual participants correspond to those members.
    ExchangeResult poll(const View& view, const std::function<std::string()>& make_challenge);
    void reset() noexcept;
};

}
