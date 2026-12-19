#include "mods/bhs_lobby_transfer.hpp"

#include <iostream>
#include <stdexcept>

namespace {

namespace transfer = rf::mods::bhs_lobby_transfer;
namespace replay = rf::replay_archive;
using Result = transfer::ReceiveResult;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void verify_transfer() {
    const replay::BhsBundle bundle{{{"scripts/lobby.bhs", {0xff, 0xfe, 0x61, 0}},
                                    {"scripts/shared.bhs", std::vector<std::uint8_t>(1300, 0x2a)},
                                    {"scripts/match.bhs", {0x61, 0x62}}},
                                   {{2, true, false}, {0, false, true}}};
    const auto bytes = replay::encode_bhs_bundle(bundle);
    const auto offer = transfer::make_offer(47, bytes);
    require(offer.has_value(), "Expected a bounded bundle offer");
    const auto announcement = transfer::encode_offer(*offer);
    auto invalid_announcement = announcement;
    invalid_announcement.back() = '/';
    require(transfer::is_transfer_packet(announcement) && transfer::decode_offer(announcement) == offer &&
            !transfer::decode_offer(invalid_announcement) && !transfer::make_offer(0, bytes),
            "Offer identity or validation changed");

    const auto first = transfer::encode_chunk(*offer, 0, bytes);
    const auto final_offset = static_cast<std::uint32_t>(transfer::chunk_size);
    const auto second = transfer::encode_chunk(*offer, final_offset, bytes);
    require(!first.empty() && !second.empty() && transfer::encode_chunk(*offer, 1, bytes).empty() &&
            transfer::encode_chunk(*offer, final_offset * 2, bytes).empty() && !transfer::decode_offer(first),
            "Chunk sender did not enforce boundaries");

    transfer::Receiver receiver;
    require(receiver.expect("current lobby", "current owner", *offer), "Expected the selected owner offer");
    require(receiver.receive("current lobby", "other member", first) == Result::ignored &&
            receiver.receive("previous lobby", "current owner", first) == Result::ignored &&
            receiver.receive("current lobby", "current owner", announcement) == Result::ignored &&
            receiver.receive("current lobby", "current owner", first) == Result::receiving && !receiver.bundle(),
            "Data outside the selected session was admitted or a partial bundle escaped");
    require(receiver.expect("current lobby", "current owner", *offer) &&
            receiver.receive("current lobby", "current owner", second) == Result::complete &&
            receiver.bundle() && *receiver.bundle() == bundle,
            "A repeated announcement interrupted ordered delivery or changed the bundle");

    auto replacement = *offer;
    ++replacement.revision;
    const auto replacement_first = transfer::encode_chunk(replacement, 0, bytes);
    const auto replacement_second = transfer::encode_chunk(replacement, final_offset, bytes);
    require(receiver.expect("current lobby", "next owner", replacement) && !receiver.bundle() &&
            receiver.receive("current lobby", "next owner", first) == Result::ignored &&
            receiver.receive("current lobby", "current owner", replacement_first) == Result::ignored &&
            receiver.receive("current lobby", "next owner", replacement_second) == Result::rejected &&
            !receiver.bundle(), "Old session data survived replacement or out-of-order bytes were accepted");

    require(receiver.expect("current lobby", "next owner", replacement) &&
            receiver.receive("current lobby", "next owner", replacement_first) == Result::receiving,
            "Could not restart a rejected transfer");
    auto altered = replacement_second;
    altered.back() ^= 1;
    require(receiver.receive("current lobby", "next owner", altered) == Result::rejected && !receiver.bundle(),
            "A modified bundle passed the offer digest check");

    const std::vector<std::uint8_t> invalid_payload{1, 0, 1, 0};
    const auto invalid_offer = transfer::make_offer(49, invalid_payload);
    require(invalid_offer && receiver.expect("current lobby", "next owner", *invalid_offer) &&
            receiver.receive("current lobby", "next owner", transfer::encode_chunk(*invalid_offer, 0, invalid_payload)) ==
                Result::rejected && !receiver.bundle(), "A valid digest bypassed the BHS bundle validation");

    auto oversized = replacement;
    oversized.size = static_cast<std::uint32_t>(replay::max_bhs_bundle_size + 1);
    require(transfer::encode_offer(oversized).empty() && !receiver.expect("current lobby", "next owner", oversized),
            "An oversized offer was accepted");
    receiver.reset();
    require(receiver.receive("current lobby", "next owner", replacement_first) == Result::ignored,
            "Reset kept the previous transfer active");
}

}

int main() try {
    verify_transfer();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
