#include "mods/lobby_mod_diagnostics.hpp"
#include "mods/lobby_profile_packet.hpp"
#include "core/platform.hpp"

#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace {
using namespace rf::mods::lobby_mod_diagnostics;

const std::string binding(64, 'a');
const std::string other_binding(64, 'b');
const std::string digest(64, 'c');
const std::string changed(64, 'd');

void check(bool value, std::string_view reason) {
    if (!value) throw std::runtime_error(std::string(reason));
}

bool has(const std::vector<Difference>& differences, std::string_view id, Change change, bool active) {
    return std::ranges::find(differences, Difference{std::string(id), change, active}) != differences.end();
}

void compare_changes() {
    const Inventory local{
        {{"absent", digest}, {"changed", digest}, {"identical", digest}},
        {{"Überlagerung", digest}, {"another", digest}, {"not-active-on-peer", changed}}
    };
    const Inventory remote{
        {{"extra", digest}, {"changed", changed}, {"identical", digest}},
        {{"another", digest}, {"Überlagerung", digest}}
    };
    const auto packet = decode(binding, encode(binding, remote));
    check(packet && packet->complete && packet->inventory == remote, "Unicode inventory survives the ASCII transport");
    const auto differences = compare(local, *packet);
    check(differences.size() == 6 &&
        has(differences, "absent", Change::missing_remotely, false) &&
        has(differences, "extra", Change::missing_locally, false) &&
        has(differences, "changed", Change::different, false) &&
        has(differences, "not-active-on-peer", Change::missing_remotely, true) &&
        has(differences, "Überlagerung", Change::order, true) &&
        has(differences, "another", Change::order, true), "Inventory and load-order differences are attributed");

    const auto incomplete = compare(local, {remote, false});
    check(!has(incomplete, "absent", Change::missing_remotely, false) &&
        !has(incomplete, "not-active-on-peer", Change::missing_remotely, true) &&
        has(incomplete, "extra", Change::missing_locally, false) &&
        has(incomplete, "changed", Change::different, false),
        "Incomplete reports may prove a difference but cannot prove a remote absence");
}

void summarize_by_mod() {
    const std::vector<Difference> differences{
        {"state:one", Change::different, true},
        {"declared:one", Change::missing_locally, true},
        {"declared:one", Change::missing_locally, false},
        {"declared:two", Change::order, true},
        {"state:three", Change::different, true},
        {"plugin:four", Change::different, false},
        {"local:five", Change::missing_remotely, true}
    };
    const auto summary = lobby_summary(differences);
    check(summary.size() == 5 && has(summary, "declared:one", Change::missing_locally, false),
        "Five distinct mods receive five rows and a missing installation takes priority");
    check(has(summary, "declared:two", Change::order, true) &&
        has(summary, "state:three", Change::different, true) &&
        has(summary, "plugin:four", Change::different, false) &&
        has(summary, "local:five", Change::missing_remotely, true),
        "Other mods preserve their only available reason");
}

void chunk_binding() {
    Inventory inventory{};
    for (unsigned i = 0; i < 15; ++i)
        inventory.installed.push_back({"required-mod-" + std::to_string(i), digest});
    const auto encoded = encode(binding, inventory);
    check(encoded.size() >= 2 && encoded.size() <= max_chunks, "The inventory spans bounded chunks");
    check(std::ranges::all_of(encoded, [](std::string_view chunk) { return chunk.size() <= max_chunk_bytes; }),
        "Every property stays within the transport budget");
    const auto packet = decode(binding, encoded);
    check(packet && packet->complete && packet->inventory == inventory, "All chunks reconstruct the inventory");
    check(!decode(other_binding, encoded), "A stale session record has no valid diagnostic packet");

    auto modified = encoded;
    modified[1].clear();
    check(!decode(binding, modified), "A missing chunk does not falsely report missing mods");
    modified = encoded;
    std::swap(modified[0], modified[1]);
    check(!decode(binding, modified), "Chunks cannot be reordered");
    modified = encoded;
    modified[1].back() = 'x';
    check(!decode(binding, modified), "Modified payloads are rejected");

    auto next = inventory;
    next.installed[0].digest = changed;
    const auto next_encoded = encode(binding, next);
    modified = encoded;
    modified[1] = next_encoded[1];
    check(!decode(binding, modified), "The content hash also rejects mixed updates bound to the same session");
}

void profiles() {
    namespace packet = rf::mods::lobby_profile_packet;
    const auto hash = [](std::string_view text) {
        return rf::sha256(std::span(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
    };
    const std::string required(1150, 'r'), full(1700, 'F');
    const auto chunks = packet::encode(binding, required, full, hash);
    const auto offer = packet::decode(binding, chunks, hash);
    check(offer.required == required && offer.full == full, "A complete host offer round trips");
    check(packet::decode(other_binding, chunks, hash).required.empty(), "Retired host offers are rejected");
    auto mixed = chunks;
    mixed[1].clear();
    check(packet::decode(binding, mixed, hash).required.empty(), "Partial profile cannot be imported");
    mixed[1] = packet::encode(binding, required, {}, hash)[1];
    check(packet::decode(binding, mixed, hash).required.empty(), "Mixed offers fail verification");
    check(packet::encode(binding, required, full + "a", hash)[0].empty(), "Oversize payload rejected");
    check(packet::encode(binding, "a.b", {}, hash)[0].empty(), "Profile contains unexpected delimiter");
    const auto basic = packet::decode(binding, packet::encode(binding, required, {}, hash), hash);
    check(basic.required == required && basic.full.empty(), "Mandatory-only offer");
}

void limits() {
    Inventory inventory{};
    for (unsigned i = 0; i < 200; ++i)
        inventory.installed.push_back({"required-mod-" + std::to_string(i), digest});
    const auto encoded = encode(binding, inventory);
    const auto packet = decode(binding, encoded);
    const auto limited = encode(binding, inventory, 1);
    const auto partial = decode(binding, limited);
    check(limited.size() == 1 && partial && !partial->complete, "Reduced budget is explicit");
    check(encoded.size() == max_chunks && packet && !packet->complete &&
        packet->inventory.installed.size() < inventory.installed.size(),
        "Oversized inventories are transmitted as explicitly incomplete results");

    const Inventory unsafe{{{"ok", digest}, {"newline\nmod", digest}, {"malformed\xff", digest},
                            {"ok", changed}, {std::string(320, 'x'), digest}}, {}};
    const auto filtered = decode(binding, encode(binding, unsafe));
    check(filtered && !filtered->complete && filtered->inventory.installed == std::vector<Entry>{{"ok", digest}},
        "Unsafe, duplicate and oversized IDs do not reach the lobby UI");

    const auto empty = decode(binding, encode(binding, {}));
    check(empty && empty->complete && empty->inventory == Inventory{}, "An empty report remains valid");
    check(encode("malformed", inventory).empty(), "No packet is written without a valid binding");
}
}

int main() try {
    compare_changes();
    summarize_by_mod();
    chunk_binding();
    profiles();
    limits();
    return 0;
} catch (const std::exception& error) {
    std::cerr << "Lobby mod diagnostics: " << error.what() << '\n';
    return 1;
}
