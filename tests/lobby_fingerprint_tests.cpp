#include "mods/lobby_fingerprint.hpp"

#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
using namespace rf::mods::lobby_fingerprint;

const std::string original_fingerprint(64, 'a');
const std::string changed_fingerprint(64, 'b');

void check(bool value, std::string_view reason) {
    if (!value) throw std::runtime_error(std::string(reason));
}

bool has(const std::vector<std::string>& ids, std::string_view which) {
    return std::ranges::find(ids, which) != ids.end();
}

struct Challenges {
    unsigned calls{};
    std::string next() {
        constexpr std::string_view hex = "123456789abcdef";
        if (calls >= hex.size()) throw std::runtime_error("Unexpected extra challenge request");
        return std::string(32, hex[calls++]);
    }
};

std::string value(char nonce, const std::string& fingerprint = original_fingerprint) {
    return "2:" + std::string(32, nonce) + ":" + fingerprint;
}

View two_members() {
    return {"lobby", "owner", "owner", "scenario", original_fingerprint,
            {{"owner", {}}, {"guest", {}}}};
}

void roundtrip() {
    Exchange host, guest;
    Challenges challenges;
    const auto generate = [&] { return challenges.next(); };
    auto view = two_members();
    auto result = host.poll(view, generate);
    check(result.status == Status::pending && result.desired_property == value('1') &&
          result.awaiting.size() == 2, "Host issues a challenge and waits for SDK readback");

    view.local = "guest";
    result = guest.poll(view, generate);
    check(result.status == Status::pending && !result.desired_property, "Guest waits for owner advertisement");
    view.members[0].property = value('1');
    result = guest.poll(view, generate);
    check(result.status == Status::pending && result.desired_property == value('1') &&
          result.awaiting == std::vector<std::string>{"guest"}, "Guest echoes owner and awaits local readback");
    check(has_current_record(result, "owner") && !has_current_record(result, "guest"),
          "Diagnostics must wait for the local record to reach the SDK cache");
    view.members[1].property = result.desired_property;
    check(guest.poll(view, generate).status == Status::matched, "Guest sees matching SDK readbacks");
    view.members[0].property.reset();
    result = guest.poll(view, generate);
    check(!result.desired_property && !has_current_record(result, "guest"),
          "An old echo cannot bind new diagnostics when the owner challenge is absent");
    view.members[0].property = value('1');
    view.local = "owner";
    result = host.poll(view, generate);
    check(result.status == Status::matched && !result.desired_property && challenges.calls == 1,
          "Host accepts both current readbacks without resending");

    view.members[1].property = value('1', changed_fingerprint);
    result = host.poll(view, generate);
    check(result.status == Status::mismatch && result.mismatching == std::vector<std::string>{"guest"} &&
          has_current_record(result, "guest"), "Host can diagnose a fresh conflicting fingerprint");
    view.local = "guest";
    view.fingerprint = changed_fingerprint;
    result = guest.poll(view, generate);
    check(result.status == Status::mismatch && result.mismatching == std::vector<std::string>{"owner"} &&
          !result.desired_property && challenges.calls == 1, "Guest republishes its own digest using owner's challenge");
}

void update_pacing() {
    UpdatePacer pacer;
    check(pacer.admit("a", false, 100) && !pacer.admit("a", false, 5099), "An update is not repeated while it runs");
    check(!pacer.admit("b", false, 1000) && pacer.admit("b", true, 1000), "A new update waits for the previous one");
    check(!pacer.admit("c", false, 2999) && pacer.admit("c", false, 3000), "A lost update holds others only briefly");
    check(pacer.admit("c", false, 8000) && !pacer.admit("c", false, 17999) && pacer.admit("c", false, 18000) &&
          !pacer.admit("c", false, 37999) && pacer.admit("c", false, 38000) &&
          !pacer.admit("c", false, 67999) && pacer.admit("c", false, 68000) && pacer.admit("c", false, 98000),
          "Unanswered repeats slow down to one in 30 seconds");
    pacer.idle();
    check(pacer.admit("c", false, 128000) && pacer.admit("c", false, 133000), "Success restores the short retry");

    pacer.reset();
    pacer.observe_roster("host", 1000);
    check(!pacer.admit("a", true, 1999) && pacer.admit("a", true, 2000), "Roster changes settle first");
    for (std::uint64_t now = 10000; now < 12900; now += 500) {
        pacer.observe_roster(std::to_string(now), now);
        check(!pacer.admit("b", true, now), "A changing roster publishes no intermediate challenge");
    }
    check(!pacer.admit("b", true, 12999) && pacer.admit("b", true, 13000), "Steady arrivals cannot block publication");
    pacer.observe_roster("12500", 20000);
    check(pacer.admit("d", true, 20000), "An unchanged roster does not delay updates");
}

void freshness() {
    Exchange host, guest;
    Challenges challenges;
    const auto generate = [&] { return challenges.next(); };
    auto view = two_members();
    check(host.poll(view, generate).desired_property == value('1'), "Initial challenge");
    for (auto& member : view.members) member.property = value('1');
    std::ranges::reverse(view.members);
    check(host.poll(view, generate).status == Status::matched && challenges.calls == 1,
          "Reordering membership retains the same round");

    view.scope = "a different save";
    auto result = host.poll(view, generate);
    check(result.status == Status::pending && result.desired_property == value('2') &&
          result.awaiting.size() == 2, "Save selection invalidates old confirmations");
    view.members[1].property = value('2');
    check(host.poll(view, generate).awaiting == std::vector<std::string>{"guest"},
          "Old remote echo cannot confirm a new challenge");
    view.members[0].property = value('2');
    check(host.poll(view, generate).status == Status::matched, "Fresh acknowledgments after scope change");
    view.members.push_back({"newcomer", {}});
    check(host.poll(view, generate).desired_property == value('3'), "Adding a member rotates the challenge");
    view.members.pop_back();
    check(host.poll(view, generate).desired_property == value('4'), "Removing a member rotates the challenge");
    view.fingerprint = changed_fingerprint;
    check(host.poll(view, generate).desired_property == value('5', changed_fingerprint),
          "Changing the host's local fingerprint rotates the challenge");

    view.fingerprint = original_fingerprint;
    view.local = "guest";
    view.members[0].property = value('2');
    view.members[1].property = value('2');
    check(guest.poll(view, generate).status == Status::matched, "Guest observes old owner round");
    view.owner = "guest";
    view.local = "owner";
    Exchange former_host;
    auto former_view = two_members();
    for (auto& member : former_view.members) member.property = value('2');
    check(former_host.poll(former_view, [] { return std::string(32, '2'); }).status == Status::matched,
          "Former host confirmed its own round");
    result = former_host.poll(view, generate);
    check(result.status == Status::pending && !result.desired_property, "New owner's old guest echo cannot lead a round");

    view.local = "guest";
    result = guest.poll(view, generate);
    check(result.status == Status::pending && result.desired_property == value('6'),
          "Promoted guest creates a fresh challenge");
    view.members[0].property = value('6');
    view.local = "owner";
    check(former_host.poll(view, generate).desired_property == value('6'),
          "Newly advertised owner challenge can be echoed");
    view.members[0].property = value('2');
    result = former_host.poll(view, generate);
    check(result.status == Status::pending && !result.desired_property, "Delayed old-owner advertisement is ignored");
}

void invalid_input() {
    Exchange host;
    Challenges challenges;
    const auto generate = [&] { return challenges.next(); };
    auto view = two_members();
    view.members.push_back({"guest", {}});
    check(host.poll(view, generate).status == Status::unknown && challenges.calls == 0,
          "Duplicate member IDs invalidate the entire view");
    view.members.pop_back();
    view.members.pop_back();
    view.owner = "guest";
    check(host.poll(view, generate).status == Status::unknown && challenges.calls == 0,
          "Missing owner invalidates the entire view");
    view = two_members();
    check(host.poll(view, [] { return std::string("invalid"); }).status == Status::pending,
          "Invalid random challenge cannot be published");
    check(host.poll(view, generate).desired_property == value('1'), "Challenge creation can be retried");
    view.members[0].property = value('1');
    for (const auto& malformed : {"", "0:abc", "1:abc", "2:123"}) {
        view.members[1].property = malformed;
        const auto result = host.poll(view, generate);
        check(result.status == Status::pending && has(result.awaiting, "guest"),
              "Malformed property contributes no matching evidence");
    }
    view.members[1].property = value('1', std::string(64, 'A'));
    check(host.poll(view, generate).status == Status::pending, "Canonical hex must be lowercase");
    view.members[1].property = value('1');
    view.members[1].property->push_back('\0');
    check(host.poll(view, generate).status == Status::pending, "Reject a trailing byte");
    view.fingerprint.clear();
    const auto result = host.poll(view, generate);
    check(result.status == Status::unknown && !result.desired_property, "Invalid local digest cannot be published");
    host.reset();
    view = two_members();
    check(host.poll(view, generate).desired_property == value('2'), "Leaving and entering a lobby resets host state");
}

void native_start() {
    Exchange host;
    Challenges challenges;
    const auto generate = [&] { return challenges.next(); };
    auto view = two_members();
    view.members.push_back({"observer", {}});
    const std::array required{std::string("owner"), std::string("guest")};
    auto result = host.poll(view, generate);
    check(start_status(view, result, required) == Status::pending, "Unconfirmed host and guest block the native start");
    view.members[0].property = value('1');
    result = host.poll(view, generate);
    check(start_status(view, result, required) == Status::pending, "A vanilla participant supplies no confirmation");
    view.members[1].property = value('0');
    result = host.poll(view, generate);
    check(start_status(view, result, required) == Status::pending, "A prior round cannot confirm the native start");
    view.members[1].property = value('1', changed_fingerprint);
    result = host.poll(view, generate);
    check(start_status(view, result, required) == Status::mismatch, "A native participant's mismatch blocks the start");
    view.members[1].property = value('1');
    view.members[2].property = value('1', changed_fingerprint);
    result = host.poll(view, generate);
    check(result.status == Status::mismatch && start_status(view, result, required) == Status::matched,
          "A service-only observer's mismatch does not affect the native start");
    const std::array missing{std::string("owner"), std::string("unmapped")};
    const std::array duplicate{std::string("owner"), std::string("guest"), std::string("guest")};
    const std::array wrong_owner{std::string("guest"), std::string("observer")};
    check(start_status(view, result, missing) == Status::unknown &&
          start_status(view, result, duplicate) == Status::unknown &&
          start_status(view, result, wrong_owner) == Status::unknown &&
          start_status(view, result, {}) == Status::unknown &&
          start_status(view, {}, required) == Status::unknown, "Missing authoritative proof has unknown status");
    view.members.push_back({"guest", value('1')});
    check(start_status(view, result, required) == Status::unknown, "Ambiguous SDK member ID has unknown status");
    view.members.pop_back();
    view.local = "guest";
    check(start_status(view, result, required) == Status::unknown, "Guest views cannot decide the host's start");
}

void automatic_start() {
    Exchange guest;
    StartWindow waiting;
    auto view = two_members();
    view.local = "guest";
    view.members[0].property = value('1');
    const std::array required{std::string("owner"), std::string("guest")};
    const auto decision = [&](std::uint64_t time) {
        const auto result = guest.poll(view, {});
        return waiting.check(start_status(view, result, required, StartRole::participant), time, 15000);
    };
    check(decision(1000) == StartDecision::wait, "Guest awaits its own SDK echo");
    view.members[1].property = value('0');
    check(decision(15999) == StartDecision::wait, "Old round is held through the last wait tick");
    check(decision(16000) == StartDecision::reject, "Missing reply expires before the game starts");
    view.members[1].property = value('1');
    check(decision(16001) == StartDecision::proceed, "Fresh agreement on the actual participants allows entry");
    view.members[0].property = value('2');
    check(decision(17000) == StartDecision::wait, "New host challenge needs a new response");
    view.members[0].property = value('2', changed_fingerprint);
    check(decision(17001) == StartDecision::reject, "Guest rejects a confirmed host mismatch immediately");
    waiting.reset();
    check(waiting.check(Status::unknown, 20000, 15000) == StartDecision::wait &&
          waiting.check(Status::unknown, 35000, 15000) == StartDecision::reject,
          "Unverified participants in an active managed lobby get a bounded wait");
    waiting.reset();
    check(waiting.check(Status::unconfirmed, 40000, 15000) == StartDecision::wait &&
          waiting.check(Status::unconfirmed, 55000, 15000) == StartDecision::reject,
          "Missing RONModBase confirmation never permits entry");
    check(waiting.check(Status::incompatible, 40000, 15000) == StartDecision::reject,
          "An incompatible protocol rejects the match immediately");
    check(waiting.check(Status::local_error, 40000, 15000) == StartDecision::reject,
          "A local verification failure rejects the match immediately");
    check(waiting.check(Status::matched, 55001, 15000) == StartDecision::proceed,
          "A later valid agreement permits a new start attempt");
}
}

int main() try {
    roundtrip();
    update_pacing();
    freshness();
    invalid_input();
    native_start();
    automatic_start();
    return 0;
} catch (const std::exception& error) {
    std::cerr << "Lobby fingerprint: " << error.what() << '\n';
    return 1;
}
