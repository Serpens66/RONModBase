#include "lobby_fingerprint.hpp"

#include <algorithm>
#include <string_view>

namespace rf::mods::lobby_fingerprint {
namespace {
constexpr std::size_t challenge_size = 32;
constexpr std::size_t fingerprint_size = 64;

bool valid_hex(std::string_view input, std::size_t size) {
    return input.size() == size && std::ranges::all_of(input, [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

struct Property {
    std::string_view challenge;
    std::string_view fingerprint;
};

std::optional<Property> parse(const std::optional<std::string>& value) {
    if (!value) return {};
    const std::string_view text(*value);
    if (text.size() != 3 + challenge_size + fingerprint_size || !text.starts_with("2:") ||
        text[2 + challenge_size] != ':') return {};
    const Property property{text.substr(2, challenge_size), text.substr(3 + challenge_size)};
    if (!valid_hex(property.challenge, challenge_size) || !valid_hex(property.fingerprint, fingerprint_size))
        return {};
    return property;
}

std::string encode(std::string_view challenge, std::string_view fingerprint) {
    std::string value("2:");
    value.append(challenge);
    value.push_back(':');
    value.append(fingerprint);
    return value;
}
}

bool has_current_record(const ExchangeResult& result, std::string_view member) noexcept {
    return result.status != Status::unknown && !std::ranges::contains(result.awaiting, member);
}

Status start_status(const View& view, const ExchangeResult& result,
                    std::span<const std::string> required, StartRole role) noexcept {
    if (result.status == Status::unknown || view.local.empty() ||
        (role == StartRole::host && view.local != view.owner) ||
        std::ranges::count(view.members, view.local, &Member::id) != 1 ||
        !std::ranges::contains(required, view.owner)) return Status::unknown;

    for (const auto& id : required) {
        if (id.empty() || std::ranges::count(required, id) != 1 ||
            std::ranges::count(view.members, id, &Member::id) != 1) return Status::unknown;
    }
    if (std::ranges::any_of(result.mismatching, [&](const auto& id) {
            return std::ranges::contains(required, id);
        })) return Status::mismatch;
    if (std::ranges::any_of(result.awaiting, [&](const auto& id) {
            return std::ranges::contains(required, id);
        })) return Status::pending;
    return Status::matched;
}

StartDecision StartWindow::check(Status status, std::uint64_t now, std::uint64_t budget) noexcept {
    if (status == Status::matched) {
        reset();
        return StartDecision::proceed;
    }
    if (status == Status::mismatch || status == Status::incompatible || status == Status::local_error)
        return StartDecision::reject;
    if (!first_check_) first_check_ = now;
    return now - *first_check_ < budget ? StartDecision::wait : StartDecision::reject;
}

void UpdatePacer::observe_roster(std::string roster, std::uint64_t now) {
    if (roster == roster_) return;
    roster_ = std::move(roster);
    // Steady arrivals must not postpone the publication without a bound.
    if (now >= settled_) changed_ = now;
    settled_ = std::min(now + 1000, changed_ + 3000);
}

bool UpdatePacer::admit(std::string update, bool landed, std::uint64_t now) {
    if (now < settled_) return false;
    if (update == last_) {
        if (now < retry_at_) return false;
        delay_ = delay_ ? std::min<std::uint64_t>(delay_ * 2, 30000) : 5000;
    } else {
        if (!last_.empty() && !landed && now < hold_until_) return false;
        last_ = std::move(update);
        delay_ = 5000;
    }
    hold_until_ = now + 2000;
    retry_at_ = now + delay_;
    return true;
}

ExchangeResult Exchange::poll(const View& view, const std::function<std::string()>& make_challenge) {
    if (view.lobby.empty() || view.owner.empty() || view.local.empty() ||
        !valid_hex(view.fingerprint, fingerprint_size)) return {};

    const Member* owner{};
    const Member* local{};
    Binding binding{view.lobby, view.owner, view.local, view.scope, {}};
    binding.roster.reserve(view.members.size());
    for (const auto& member : view.members) {
        if (member.id.empty()) return {};
        if (member.id == view.owner) owner = &member;
        if (member.id == view.local) local = &member;
        binding.roster.push_back(member.id);
    }
    std::ranges::sort(binding.roster);
    if (!owner || !local || std::ranges::adjacent_find(binding.roster) != binding.roster.end()) return {};

    const bool hosting = local == owner;
    if (!binding_ || binding_->lobby != binding.lobby) {
        reset();
    } else if (binding_->owner != binding.owner ||
        (hosting && (*binding_ != binding || local_fingerprint_ != view.fingerprint))) {
        // A newly appointed owner may still have the value it echoed as a guest.
        if (!challenge_.empty()) retired_challenges_.insert(challenge_);
        challenge_.clear();
    }
    binding_ = binding;
    local_fingerprint_ = view.fingerprint;

    std::string_view active_challenge;
    if (hosting) {
        if (challenge_.empty() && make_challenge) {
            auto candidate = make_challenge();
            if (valid_hex(candidate, challenge_size) && !retired_challenges_.contains(candidate))
                challenge_ = std::move(candidate);
        }
        active_challenge = challenge_;
    } else if (const auto property = parse(owner->property);
        property && !retired_challenges_.contains(property->challenge)) {
        if (!challenge_.empty() && challenge_ != property->challenge)
            retired_challenges_.insert(challenge_);
        challenge_ = property->challenge;
        active_challenge = challenge_;
    }

    ExchangeResult result;
    if (active_challenge.empty()) {
        result.status = Status::pending;
        result.awaiting = std::move(binding.roster);
        return result;
    }

    auto desired = encode(active_challenge, view.fingerprint);
    if (local->property != desired) result.desired_property = std::move(desired);
    for (const auto& member : view.members) {
        const auto property = parse(member.property);
        if (!property || property->challenge != active_challenge ||
            (&member == local && property->fingerprint != view.fingerprint)) {
            result.awaiting.push_back(member.id);
        } else if (property->fingerprint != view.fingerprint) {
            result.mismatching.push_back(member.id);
        }
    }
    std::ranges::sort(result.awaiting);
    std::ranges::sort(result.mismatching);
    result.status = !result.mismatching.empty() ? Status::mismatch :
        !result.awaiting.empty() ? Status::pending : Status::matched;
    return result;
}

void Exchange::reset() noexcept {
    binding_.reset();
    local_fingerprint_.clear();
    challenge_.clear();
    retired_challenges_.clear();
}

}
