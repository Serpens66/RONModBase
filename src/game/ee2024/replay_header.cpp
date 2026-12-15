#include "replay_header.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <string_view>

namespace rf::replay_header {
namespace {

class Reader {
    void* source_;
    ReadPrefix read_;

    template<class T>
    bool number(T& result) noexcept {
        return read_(source_, {reinterpret_cast<std::uint8_t*>(&result), sizeof(T)});
    }

public:
    Reader(void* source, ReadPrefix read) noexcept : source_(source), read_(read) {}

    bool skip(std::size_t count) noexcept {
        std::array<std::uint8_t, 512> scratch;
        while (count) {
            const auto part = std::min(count, scratch.size());
            if (!read_(source_, std::span{scratch}.first(part))) return false;
            count -= part;
        }
        return true;
    }

    bool marker(std::uint8_t expected) noexcept {
        std::uint8_t value{};
        return number(value) && value == expected;
    }

    bool string(std::wstring* result = nullptr) {
        static_assert(sizeof(wchar_t) == 2);
        // String::walk_data writes a DWORD code-unit count. Its source count
        // has the native String field's 16-bit range.
        std::uint32_t count{};
        if (!number(count) || count > UINT16_MAX) return false;
        const auto size = count * sizeof(wchar_t);
        if (!result) return skip(size);
        result->resize(count);
        if (!count) return true;
        return read_(source_, {reinterpret_cast<std::uint8_t*>(result->data()), size}) &&
               result->find(L'\0') == result->npos;
    }

    bool seat() {
        std::uint16_t flags{};
        if (!marker(0x50) || !number(flags)) return false;
        return !(flags & 1) || (skip(57) && string());
    }

    bool id(PackageSelection& package) noexcept { return number(package.id); }
    bool map_selection(Selection& selection) noexcept {
        // GameInfo::walk_data writes 24 bytes before its 29 one-byte
        // settings. Map style and size are settings 1 and 2, respectively.
        return skip(24 + 1) && number(selection.map_style) && number(selection.map_size_slot) && skip(26 + 1);
    }

    bool world_start(WorldStart& result) {
        constexpr std::size_t game_block_size = 0x6e4 - 0x550;
        constexpr std::size_t object_count_offset = 0x6c0 - 0x550;
        constexpr std::uint32_t semaphore_bits = 256;
        constexpr std::uint32_t semaphore_bytes = semaphore_bits / 8;
        std::uint32_t bits{}, bytes{};
        std::array<std::uint8_t, semaphore_bytes> semaphore{};
        std::wstring save_name;
        if (!skip(object_count_offset) || !number(result.object_count) ||
            !skip(game_block_size - object_count_offset - sizeof(result.object_count)) ||
            !number(bits) || bits != semaphore_bits || !number(bytes) || bytes != semaphore_bytes ||
            !read_(source_, semaphore) || !skip(sizeof(std::uint32_t)) || !string(&save_name))
            return false;
        result.starts_from_save = !save_name.empty();
        result.half_world = (semaphore[1] & 2) != 0;
        result.alternate_start = (semaphore[2] & 2) != 0;
        return true;
    }
};

bool read_span(void* source, std::span<std::uint8_t> output) noexcept {
    auto& remaining = *static_cast<std::span<const std::uint8_t>*>(source);
    if (output.size() > remaining.size()) return false;
    std::memcpy(output.data(), remaining.data(), output.size());
    remaining = remaining.subspan(output.size());
    return true;
}

std::optional<Selection> read_game_info(Reader& reader) {
    std::wstring title;
    constexpr std::wstring_view version = L"00.2024.06.2000";
    Selection selection;
    if (!reader.marker(0x16) || !reader.marker(0x42) || !reader.string(&title) ||
        title.find(version) == title.npos || !reader.map_selection(selection))
        return std::nullopt;
    for (unsigned seat = 0; seat < 8; ++seat)
        if (!reader.seat()) return std::nullopt;
    if (!reader.id(selection.scenario) ||
        !reader.string(&selection.scenario_script) || !reader.string(&selection.scenario_path) ||
        !reader.string(&selection.scenario.directory) || !reader.id(selection.game) ||
        !reader.string(&selection.game.directory))
        return std::nullopt;
    return selection;
}

}

std::optional<Selection> read_selection(std::span<const std::uint8_t> bytes) {
    return read_selection(&bytes, read_span);
}

std::optional<Selection> read_selection(void* source, ReadPrefix read, WorldStart* start) {
    Reader reader(source, read);
    auto selection = read_game_info(reader);
    if (selection && start) {
        if (!reader.world_start(*start)) return std::nullopt;
        start->map_style = selection->map_style;
        start->map_size_slot = selection->map_size_slot;
    }
    return selection;
}

std::optional<WorldStart> read_world_start(std::span<const std::uint8_t> bytes) {
    WorldStart result;
    if (!read_selection(&bytes, read_span, &result)) return std::nullopt;
    return result;
}

}
