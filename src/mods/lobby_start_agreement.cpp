#include "lobby_start_agreement.hpp"
#include "core/platform.hpp"
#include <algorithm>

namespace rf::mods::lobby_start_agreement {
namespace {
using lobby_fingerprint::StartRole;
using lobby_fingerprint::Status;

constexpr std::size_t nonce_size = 32;
constexpr std::size_t digest_size = 64;
constexpr std::size_t fingerprint_record_size = 3 + nonce_size + digest_size;
constexpr std::size_t token_size = nonce_size + 1 + digest_size;
constexpr std::string_view open_prefix = "2:p:";
constexpr std::string_view commit_prefix = "2:c:";
constexpr std::string_view ack_prefix = "c:";
constexpr std::string_view withdrawal = "0";

bool valid_hex(std::string_view value, std::size_t size) {
    return value.size() == size && std::ranges::all_of(value, [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

std::string_view challenge(const lobby_fingerprint::Member& member, std::string_view fingerprint) {
    if (!member.property || member.property->size() != fingerprint_record_size) return {};
    const std::string_view value(*member.property);
    const auto nonce = value.substr(2, nonce_size);
    if (!value.starts_with("2:") || value[2 + nonce_size] != ':' ||
        !valid_hex(nonce, nonce_size) || value.substr(3 + nonce_size) != fingerprint) return {};
    return nonce;
}

struct Proposal {
    std::string_view token;
    bool committed{};
};

Proposal read_proposal(const std::optional<std::string>& value, std::string_view binding) {
    if (!value) return {};
    const std::string_view text(*value);
    const bool committed = text.starts_with(commit_prefix);
    if ((!committed && !text.starts_with(open_prefix)) || text.size() != open_prefix.size() + token_size)
        return {};
    const auto token = text.substr(open_prefix.size());
    if (token[nonce_size] != ':' || !valid_hex(token.substr(0, nonce_size), nonce_size) ||
        token.substr(nonce_size + 1) != binding) return {};
    return {token, committed};
}

std::string roster_binding(const lobby_fingerprint::View& view, std::string_view nonce,
                           std::span<const std::string> required) {
    std::string text("RoNFixes start agreement v2");
    const auto append = [&](std::string_view field) {
        text += std::to_string(field.size());
        text += ':';
        text.append(field);
    };
    append(view.lobby);
    append(view.owner);
    append(nonce);
    append(view.fingerprint);
    for (const auto& id : required) append(id);
    return rf::sha256(std::span(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
}
std::optional<std::string> bind_fingerprint(std::string_view domain, std::string_view simulation, std::string_view manifest) {
    if (!valid_hex(simulation, digest_size)) return std::nullopt;
    if (manifest.empty()) return std::string(simulation);
    if (!valid_hex(manifest, digest_size)) return std::nullopt;
    std::string material(domain);
    material.append(simulation);
    material += '\n';
    material.append(manifest);
    return rf::sha256({reinterpret_cast<const std::uint8_t*>(material.data()), material.size()});
}
}

std::optional<std::string> replay_fingerprint(std::string_view simulation, std::string_view manifest) {
    return bind_fingerprint("RONModBase lobby replay manifest v1\n", simulation, manifest);
}

std::optional<std::string> bhs_fingerprint(std::string_view simulation, std::string_view manifest) {
    return bind_fingerprint("RONModBase lobby BHS sources v1\n", simulation, manifest);
}

void ReplayStartPermit::grant(std::string_view manifest) {
    reset();
    if (valid_hex(manifest, digest_size)) manifest_ = manifest;
}

bool ReplayStartPermit::consume(std::string_view manifest) noexcept {
    const bool match = !manifest_.empty() && manifest == manifest_;
    reset();
    return match;
}

void ReplaySimulationScope::bind(std::uintptr_t game, std::uint32_t thread, std::string digest) noexcept {
    reset();
    if (!game || !thread || !valid_hex(digest, digest_size)) return;
    game_ = game;
    thread_ = thread;
    digest_ = std::move(digest);
}

std::string_view ReplaySimulationScope::read(std::uintptr_t game, std::uint32_t thread) const noexcept {
    return game && thread && game == game_ && thread == thread_ ? std::string_view(digest_) : std::string_view{};
}

void ReplaySimulationScope::reset() noexcept {
    game_ = 0;
    thread_ = 0;
    digest_.clear();
}

void Agreement::retire() {
    if (!authored_.empty()) retired_.insert(authored_);
    if (!observed_.empty()) retired_.insert(observed_);
    authored_.clear();
    observed_.clear();
}

void Agreement::invalidate() {
    retire();
    binding_.clear();
}

void Agreement::reset() noexcept {
    lobby_.clear();
    owner_.clear();
    local_.clear();
    required_.clear();
    binding_.clear();
    authored_.clear();
    observed_.clear();
    retired_.clear();
}

Result Agreement::poll(const lobby_fingerprint::View& view,
                       const lobby_fingerprint::ExchangeResult& fingerprints,
                       std::span<const std::string> required,
                       const std::optional<std::string>& owner_proposal,
                       std::span<const Vote> votes,
                       bool request_start,
                       const std::function<std::string()>& make_nonce) {
    const bool hosting = !view.owner.empty() && view.local == view.owner;
    if (view.lobby != lobby_) {
        reset();
        lobby_ = view.lobby;
    }
    // Retire on an observed roster or role change even while SDK fingerprints
    // are still pending. A rejoin must not resurrect the previous approval.
    std::vector<std::string> sorted(required.begin(), required.end());
    std::ranges::sort(sorted);
    if (owner_ != view.owner || local_ != view.local || required_ != sorted) {
        retire();
        binding_.clear();
        owner_ = view.owner;
        local_ = view.local;
        required_ = std::move(sorted);
    }

    Result result;
    result.status = lobby_fingerprint::start_status(view, fingerprints, required, StartRole::participant);
    if (result.status != Status::matched || (hosting && !request_start)) {
        retire();
        if (hosting && owner_proposal && *owner_proposal != withdrawal)
            result.propose = withdrawal;
    }
    if (result.status != Status::matched) return result;
    result.status = Status::pending;
    if (hosting && !request_start) return result;

    const auto owner = std::ranges::find(view.members, view.owner, &lobby_fingerprint::Member::id);
    if (owner == view.members.end() || !valid_hex(view.fingerprint, digest_size)) return result;
    const auto nonce = challenge(*owner, view.fingerprint);
    if (nonce.empty()) return result;
    for (const auto& member : view.members)
        if (std::ranges::contains(required, member.id) && challenge(member, view.fingerprint) != nonce)
            return result;

    const auto binding = roster_binding(view, nonce, required_);
    if (binding_ != binding) {
        retire();
        binding_ = binding;
    }
    // Nobody else has to agree. A joining player changes the required roster
    // and the challenge, so this result cannot carry over to them.
    if (hosting && required_.size() == 1) {
        retire();
        result.status = Status::matched;
        return result;
    }
    const auto proposal = read_proposal(owner_proposal, binding);
    // The host knows its own proposal. Its vote travels in the same update.
    const bool host_votes = hosting && std::ranges::contains(required, view.local);
    if (hosting) {
        if (authored_.empty() && make_nonce) {
            const auto next = make_nonce();
            if (valid_hex(next, nonce_size)) {
                auto token = next + ':' + binding;
                if (!retired_.contains(token) && token != proposal.token) authored_ = std::move(token);
            }
        }
        if (authored_.empty()) return result;
        if (proposal.token != authored_) {
            result.propose = std::string(open_prefix) + authored_;
            if (host_votes) result.vote = authored_;
            return result;
        }
    } else {
        if (owner_proposal && *owner_proposal == withdrawal) {
            retire();
            return result;
        }
        if (proposal.token.empty() || retired_.contains(proposal.token)) return result;
        if (observed_ != proposal.token) {
            retire();
            observed_ = proposal.token;
        }
    }

    const std::string acknowledged = std::string(ack_prefix) + std::string(proposal.token);
    bool unanimous = true;
    bool all_acknowledged = true;
    bool local_acknowledged = !std::ranges::contains(required, view.local);
    for (const auto& id : required) {
        if (std::ranges::count(votes, id, &Vote::id) > 1) {
            result.status = Status::unknown;
            result.vote.reset();
            return result;
        }
        const auto vote = std::ranges::find(votes, id, &Vote::id);
        const bool acknowledged_vote = vote != votes.end() && vote->value == acknowledged;
        const bool yes = acknowledged_vote || (vote != votes.end() && vote->value == proposal.token);
        unanimous &= yes;
        all_acknowledged &= acknowledged_vote;
        if (id == view.local) {
            local_acknowledged = acknowledged_vote;
            if (!yes) result.vote = proposal.token;
        }
    }
    if (!unanimous) return result;
    if (!proposal.committed) {
        if (hosting) result.propose = std::string(commit_prefix) + authored_;
        if (host_votes) result.vote = acknowledged;
        return result;
    }

    // The host waits until every required peer has read and acknowledged the
    // commit. A guest can proceed once its own acknowledgement is visible.
    if (!local_acknowledged) result.vote = acknowledged;
    else if (!hosting || all_acknowledged) result.status = Status::matched;
    return result;
}

}
