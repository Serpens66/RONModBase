#include "mods/lobby_start_agreement.hpp"
#include "mods/virtual_lobby.hpp"
#include <array>
#include <iostream>
#include <stdexcept>

namespace {
namespace fp = rf::mods::lobby_fingerprint;
namespace start = rf::mods::lobby_start_agreement;
using fp::Status;

const std::string digest(64, 'b');
const std::string fingerprint_property = "2:" + std::string(32, 'a') + ':' + digest;
const std::array required{std::string("owner"), std::string("guest")};

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct TestLobby {
    fp::View view{"lobby", "owner", "owner", "", digest, {
        {"owner", fingerprint_property}, {"guest", fingerprint_property}, {"observer", {}}}};
    fp::Exchange host_fingerprints, guest_fingerprints;
    start::Agreement host, guest;
    std::optional<std::string> proposal;
    std::array<start::Vote, 2> votes{{{"owner", {}}, {"guest", {}}}};
    char next_nonce = '1';

    start::Result owner(bool request = true) {
        view.local = view.owner;
        const auto fingerprints = host_fingerprints.poll(view, [] { return std::string(32, 'a'); });
        return host.poll(view, fingerprints, required, proposal, votes, request,
            [&] { return std::string(32, next_nonce++); });
    }

    start::Result participant(std::span<const std::string> participants = required) {
        view.local = view.owner == "owner" ? "guest" : "owner";
        const auto fingerprints = guest_fingerprints.poll(view, {});
        return guest.poll(view, fingerprints, participants, proposal, votes, false, {});
    }

    void open() {
        const auto result = owner();
        check(result.status == Status::pending && result.propose && result.propose->starts_with("2:p:"),
              "Only a current host request can open a proposal");
        check(!participant().vote, "A local submission is not a guest-visible proposal");
        proposal = result.propose;
    }

    void commit() {
        votes[0].value = owner().vote;
        votes[1].value = participant().vote;
        const auto result = owner();
        check(result.status == Status::pending && result.propose && result.propose->starts_with("2:c:"),
              "Host commits only after unanimous readback");
        check(participant().status == Status::pending, "Guest awaits the committed property");
        proposal = result.propose;
    }

    void acknowledge() {
        const auto host_ack = owner();
        const auto guest_ack = participant();
        check(host_ack.status == Status::pending && guest_ack.status == Status::pending &&
              host_ack.vote && host_ack.vote == guest_ack.vote && host_ack.vote->starts_with("c:"),
              "Every participant acknowledges its observed commit");
        votes[0].value = host_ack.vote;
        check(owner().status == Status::pending, "Host cannot launch before every guest reads the commit");
        votes[1].value = guest_ack.vote;
    }
};

void unanimous_readback() {
    TestLobby lobby;
    check(!lobby.owner(false).propose, "Lobby readiness by itself does not open a start");
    lobby.open();
    const auto host = lobby.owner();
    const auto guest = lobby.participant();
    check(host.status == Status::pending && guest.status == Status::pending &&
              host.vote && host.vote == guest.vote,
          "Host and guest vote for the identical bound proposal");
    lobby.votes[0].value = host.vote;
    check(!lobby.owner().propose, "No commit before the guest vote is visible");
    lobby.votes[1].value = guest.vote;
    const auto commit = lobby.owner();
    check(commit.status == Status::pending && commit.propose && commit.propose->starts_with("2:c:"),
          "Host needs committed readback before admission");
    check(lobby.participant().status == Status::pending, "Guest cannot substitute its own start decision");
    lobby.proposal = commit.propose;
    lobby.acknowledge();
    check(lobby.owner().status == Status::matched && lobby.participant().status == Status::matched,
          "Independent start observations agree on unanimous current readback");
    const std::array reverse_order{required[1], required[0]};
    check(lobby.participant(reverse_order).status == Status::matched, "Participant order is canonical");
    lobby.votes[1].value.reset();
    check(lobby.owner().status == Status::pending && lobby.participant().status == Status::pending,
          "A commit cannot substitute for a missing vote");
}

void host_updates() {
    TestLobby lobby;
    const std::array alone{required[0]};
    auto single = lobby.view;
    single.members.resize(1);
    const auto pending = lobby.host.poll(single, {}, alone, {}, {}, true, [] { return std::string(32, '9'); });
    check(pending.status == Status::unknown && !pending.propose, "A lone host still needs its own readback");
    const auto solo = lobby.host.poll(single,
        lobby.host_fingerprints.poll(single, [] { return std::string(32, 'a'); }), alone, {}, {}, true,
        [] { return std::string(32, '9'); });
    check(solo.status == Status::matched && !solo.propose && !solo.vote, "A lone host negotiates with nobody");

    lobby.host_fingerprints.reset();
    const auto open = lobby.owner();
    check(open.status == Status::pending && open.propose && open.vote == open.propose->substr(4),
          "A joined guest ends the lone approval; the host votes with its proposal");
    lobby.proposal = open.propose;
    lobby.votes[0].value = open.vote;
    check(!lobby.owner().vote && !lobby.owner().propose, "The host waits for the guest without another update");
    lobby.votes[1].value = lobby.participant().vote;
    const auto commit = lobby.owner();
    check(commit.status == Status::pending && commit.propose && commit.vote == "c:" + commit.propose->substr(4),
          "The host acknowledges with its commit");
    lobby.proposal = commit.propose;
    lobby.votes[0].value = commit.vote;
    const auto waiting = lobby.owner();
    check(waiting.status == Status::pending && !waiting.vote && !waiting.propose,
          "The combined update does not replace the guest acknowledgement");
    lobby.votes[1].value = lobby.participant().vote;
    check(lobby.owner().status == Status::matched && lobby.participant().status == Status::matched,
          "Two host updates complete the agreement");
}

void cancelled_attempt() {
    TestLobby lobby;
    lobby.open();
    lobby.commit();
    lobby.acknowledge();
    check(lobby.participant().status == Status::matched, "Guest observed the original commit");
    const auto old_proposal = lobby.proposal;
    const auto withdrawal = lobby.owner(false);
    check(withdrawal.propose == "0" && withdrawal.status == Status::pending, "Host withdraws the old start");
    lobby.proposal = withdrawal.propose;
    check(lobby.participant().status == Status::pending, "Withdrawal retires the guest's observation");
    lobby.proposal = old_proposal;
    check(lobby.participant().status == Status::pending, "Delayed old commit cannot undo a withdrawal");
    const auto newer = lobby.owner();
    check(newer.propose && newer.propose != old_proposal && newer.propose->starts_with("2:p:"),
          "Retry uses a fresh proposal");
    lobby.proposal = newer.propose;
    check(lobby.participant().vote != lobby.votes[1].value && lobby.owner().status == Status::pending,
          "Previous votes cannot authorize a retry");
}

void temporary_loss_of_evidence() {
    TestLobby lobby;
    lobby.open();
    lobby.commit();
    lobby.acknowledge();
    check(lobby.owner().status == Status::matched, "Original commit authorizes the current roster");

    const auto old_proposal = lobby.proposal;
    const auto installed = lobby.view.members[1].property;
    lobby.view.members[1].property = "1:" + std::string(32, 'a') + ':' + digest;
    const auto pending = lobby.owner();
    check(pending.status == Status::pending && pending.propose == "0",
          "A protocol-v1 value cannot confirm a protocol-v2 start");
    check(lobby.participant().status == Status::pending,
          "The guest also revokes its previously confirmed agreement");
    lobby.view.members[1].property = installed;
    check(lobby.participant().status == Status::pending,
          "Restored evidence cannot resurrect a retired commit");
    const auto next = lobby.owner();
    check(next.propose && next.propose != old_proposal, "The host needs a new attempt");
}

std::string member_property(std::string_view fingerprint) {
    return "2:" + std::string(32, 'a') + ':' + std::string(fingerprint);
}

void replay_manifest_agreement() {
    const std::string manifest(64, 'c');
    const std::string different(64, 'd');
    const auto replay = start::replay_fingerprint(digest, manifest);
    const auto other = start::replay_fingerprint(digest, different);
    check(start::replay_fingerprint(digest, {}) == digest && replay && other &&
          *replay != digest && *other != *replay, "The replay manifest did not bind the ordinary lobby fingerprint");
    check(!start::replay_fingerprint(digest, "unknown") &&
          !start::replay_fingerprint("bad", manifest), "Invalid replay or simulation digests entered the exchange");

    TestLobby lobby;
    lobby.view.fingerprint = *replay;
    lobby.view.members[0].property = member_property(*replay);
    // A participant who only has the matching mods still needs the exact replay.
    check(lobby.owner().status == Status::mismatch && !lobby.owner().propose,
          "Ordinary game approval admitted a replay");
    lobby.view.members[1].property = member_property(*other);
    check(lobby.owner().status == Status::mismatch, "Another archive with the same mods admitted a replay");
    lobby.view.members[1].property = member_property(*replay);
    lobby.open();
    lobby.commit();
    lobby.acknowledge();
    check(lobby.owner().status == Status::matched && lobby.participant().status == Status::matched,
          "Two current observations of the same manifest did not admit replay forwarding");
    lobby.view.members[1].property.reset();
    check(lobby.owner().status == Status::pending && lobby.participant().status == Status::pending,
          "A withdrawn local replay offer left an approved start");

    start::ReplayStartPermit permit;
    check(!permit.consume(manifest), "No native entry check still admitted a replay");
    permit.grant(manifest);
    check(!permit.consume(different) && !permit.consume(manifest), "A replaced file reused a permit");
    permit.grant(manifest);
    check(permit.consume(manifest) && !permit.consume(manifest), "A permit was reused by another native open");
    permit.grant(manifest);
    permit.reset();
    check(!permit.consume(manifest), "A previous Game::run call left a live replay permit");

    start::ReplaySimulationScope recording;
    check(recording.read(1, 2).empty(), "An unchecked native entry supplied a simulation digest");
    recording.bind(1, 2, digest);
    permit.grant(manifest);
    check(permit.consume(manifest) && recording.read(1, 2) == digest &&
          recording.read(3, 2).empty() && recording.read(1, 3).empty(),
          "The recorder used a bound manifest, the wrong game or the wrong thread");
    recording.reset();
    check(recording.read(1, 2).empty(), "A finished game left its simulation identity available");
    recording.bind(1, 2, "invalid");
    check(recording.read(1, 2).empty(), "An invalid simulation digest was pinned");
}

void bhs_source_agreement() {
    const std::string source(64, 'c');
    const auto checked = start::bhs_fingerprint(digest, source);
    const auto different = start::bhs_fingerprint(digest, std::string(64, 'd'));
    check(start::bhs_fingerprint(digest, {}) == digest && checked && different &&
          *checked != digest && *different != *checked && checked != start::replay_fingerprint(digest, source),
          "BHS source agreement did not bind the bundle or changed the ordinary lobby");
    check(!start::bhs_fingerprint(digest, "invalid"), "An unverified BHS digest entered the agreement");

    TestLobby lobby;
    lobby.view.fingerprint = *checked;
    lobby.view.members[0].property = member_property(*checked);
    lobby.view.members[1].property = member_property(*different);
    check(lobby.owner().status == Status::mismatch && !lobby.owner().propose,
          "A different BHS bundle or script order passed the start agreement");
    lobby.view.members[1].property = member_property(*checked);
    lobby.open();
    lobby.commit();
    lobby.acknowledge();
    check(lobby.owner().status == Status::matched && lobby.participant().status == Status::matched,
          "Matching BHS sources did not participate in the ordinary start agreement");
}

void virtual_xml_agreement() {
    using rf::mod_settings::VirtualLobbyPlan;
    const VirtualLobbyPlan ordinary{};
    VirtualLobbyPlan plan, other;
    plan.digest = std::string(64, 'c');
    other.digest = std::string(64, 'd');
    const auto session = plan.bind(digest);
    check(!ordinary.blocked() && ordinary.bind(digest) == digest &&
          ordinary.gate(Status::matched) == Status::matched, "Unselected XML changed an ordinary session");
    check(plan.blocked() && session != digest && session != other.bind(digest) &&
          session != plan.bind(other.digest) && session != start::bhs_fingerprint(digest, plan.digest) &&
          session != start::replay_fingerprint(digest, plan.digest),
          "XML did not independently bind the existing session and selected output");
    for (const auto status : {Status::unknown, Status::pending, Status::mismatch, Status::unconfirmed,
                              Status::incompatible, Status::local_error})
        check(plan.gate(status) == status, "Virtual XML hid an existing start failure");

    TestLobby lobby;
    lobby.view.members.resize(2);
    lobby.view.fingerprint = session;
    lobby.view.members[0].property = member_property(session);
    // A previous client understands v2 but offers only the unextended simulation digest.
    check(lobby.owner().status == Status::mismatch, "A peer without the XML contract passed");
    auto guest_view = lobby.view;
    guest_view.local = "guest";
    guest_view.fingerprint = digest;
    const auto old_peer = lobby.guest_fingerprints.poll(guest_view, {});
    check(old_peer.status == Status::mismatch &&
          lobby.guest.poll(guest_view, old_peer, required, {}, {}, false, {}).status == Status::mismatch,
          "The older peer did not detect the incompatible host");
    lobby.view.members[1].property.reset();
    check(lobby.owner().status == Status::pending, "Missing XML readback passed");
    lobby.view.members[1].property = member_property(other.bind(digest));
    check(lobby.owner().status == Status::mismatch, "Different virtual XML was accepted");

    lobby.view.members[1].property = member_property(session);
    const auto matching = lobby.host_fingerprints.poll(lobby.view, {});
    check(matching.status == Status::matched, "Identical XML plans did not match in the exchange");
    const auto held = lobby.owner(!plan.blocked());
    check(held.status == Status::pending && !held.propose && !held.vote,
          "The XML hold generated a start proposal or vote");
    // Inject a full unanimous transport readback to test the independent final guard.
    lobby.open();
    lobby.commit();
    lobby.acknowledge();
    const auto owner = lobby.owner().status;
    const auto guest = lobby.participant().status;
    fp::StartWindow window;
    check(owner == Status::matched && guest == Status::matched &&
          plan.gate(owner) == Status::local_error && plan.gate(guest) == Status::local_error &&
          window.check(plan.gate(owner), 100, 15000) == fp::StartDecision::reject,
          "Unanimous transport readback bypassed the XML simulation hold");
    const auto committed = lobby.proposal;
    lobby.view.members[1].property = member_property(other.bind(digest));
    const auto revoked = lobby.owner();
    check(revoked.status == Status::mismatch && revoked.propose == "0" &&
          lobby.participant().status != Status::matched, "Changed XML left a live approval");
    lobby.view.members[1].property = member_property(session);
    const auto fresh = lobby.owner();
    check(lobby.participant().status == Status::pending && fresh.status == Status::pending &&
          fresh.propose && fresh.propose != committed,
          "Restored XML revived an old commit and votes");

    TestLobby alone;
    alone.view.members.resize(1);
    alone.view.fingerprint = session;
    alone.view.members[0].property = member_property(session);
    const std::array only_owner{required[0]};
    const auto local = alone.host_fingerprints.poll(alone.view, [] { return std::string(32, 'a'); });
    const auto single = alone.host.poll(alone.view, local, only_owner, {}, {}, true, {});
    check(single.status == Status::matched && plan.gate(single.status) == Status::local_error,
          "The lone owner shortcut bypassed the XML hold");
}

void invalidation() {
    TestLobby lobby;
    lobby.open();
    lobby.commit();
    lobby.acknowledge();
    check(lobby.participant().status == Status::matched, "Guest has the original ready generation");
    const std::array different_roster{required[0]};
    check(lobby.guest.poll(lobby.view, {}, different_roster, lobby.proposal, lobby.votes, false, {}).status ==
              Status::unknown,
          "A roster change is observed even if SDK fingerprints are unavailable");
    check(lobby.participant().status == Status::pending,
          "A departed and rejoined participant cannot revive its previous approval");
    const auto previous = lobby.proposal;
    lobby.view.lobby = "new-lobby";
    check(lobby.participant().status == Status::pending, "Prior lobby approvals cannot be replayed");
    lobby.view.lobby = "lobby";
    lobby.view.members[1].property = "2:" + std::string(32, 'a') + ':' + std::string(64, 'c');
    const auto mismatch = lobby.owner();
    check(mismatch.status == Status::mismatch && mismatch.propose == "0",
          "Content mismatch revokes the host proposal");
    lobby.view.members[1].property = fingerprint_property;
    check(lobby.owner().propose != previous, "Restored content requires a new proposal");
    lobby.view.owner = "guest";
    check(lobby.participant().status == Status::pending, "Promoted guest cannot inherit prior owner's commit");
}
}

int main() try {
    unanimous_readback();
    host_updates();
    cancelled_attempt();
    temporary_loss_of_evidence();
    invalidation();
    replay_manifest_agreement();
    bhs_source_agreement();
    virtual_xml_agreement();
    return 0;
} catch (const std::exception& error) {
    std::cerr << "Lobby start agreement: " << error.what() << '\n';
    return 1;
}
