#include "game/ee2024/automatic_script_checkpoint.hpp"

#include <iostream>
#include <stdexcept>

namespace {

namespace checkpoint = rf::automatic_script_checkpoint;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void verify_automatic_script_checkpoint() {
    std::vector<std::uint8_t> bytes(checkpoint::payload_size);
    require(!checkpoint::decode(bytes), "An absent checkpoint looked like an explicit empty checkpoint");
    const checkpoint::State empty{};
    require(checkpoint::encode(empty, bytes) && checkpoint::decode(bytes) == empty,
            "An empty automatic-script checkpoint did not survive a round trip");

    const checkpoint::State original{
        {{10, L"Same name", false}, {4, L"Crown \U0001F451", true}},
        {{6, L"Same name", true}},
        {10, 4, 6, 3}};
    require(checkpoint::encode(original, bytes), "Could not write an automatic-script checkpoint");
    auto expected = original;
    expected.owned_indices = {3, 4, 6, 10};
    require(checkpoint::decode(bytes) == expected, "The checkpoint changed dispatch order, pause flags or ownership");
    const auto canonical = bytes;
    require(checkpoint::encode(expected, bytes) && bytes == canonical,
            "Owned index insertion order changed the checkpoint checksum input");
    require(!checkpoint::decode(std::span<const std::uint8_t>(bytes).first(bytes.size() - 1)),
            "A truncated checkpoint was accepted");

    bytes[4] = 2;
    require(!checkpoint::decode(bytes), "An unknown checkpoint version was accepted");
    bytes = canonical;
    bytes[8] = 0xff;
    bytes[9] = 0xff;
    require(!checkpoint::decode(bytes), "An excessive dispatch count was accepted");
    bytes = canonical;
    bytes[12] = 7;
    require(!checkpoint::decode(bytes), "Noncanonical owned index order was accepted");
    bytes = canonical;
    bytes[12 + 4 * expected.owned_indices.size() + 6] = 2;
    require(!checkpoint::decode(bytes), "An unknown pause flag was accepted");
    bytes = canonical;
    bytes.back() = 1;
    require(!checkpoint::decode(bytes), "A checkpoint with nonzero padding was accepted");

    auto invalid = original;
    invalid.after.front().file_index = invalid.before.front().file_index;
    require(!checkpoint::encode(invalid, bytes), "A duplicate dispatch registry index was accepted");
    invalid = original;
    invalid.owned_indices.push_back(invalid.owned_indices.back());
    require(!checkpoint::encode(invalid, bytes), "A duplicate owned registry index was accepted");
    invalid = original;
    invalid.before.front().file_index = 9;
    require(!checkpoint::encode(invalid, bytes), "An unowned dispatch registry index was accepted");
    invalid = original;
    invalid.before.front().name = L"C:\\scripts\\no nukes";
    require(!checkpoint::encode(invalid, bytes), "A machine-local path was accepted as an entry name");
    invalid.before.front().name = std::wstring(1, static_cast<wchar_t>(0xd800));
    require(!checkpoint::encode(invalid, bytes), "Invalid UTF-16 was accepted as an entry name");
}

}

int main() {
    try {
        verify_automatic_script_checkpoint();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
