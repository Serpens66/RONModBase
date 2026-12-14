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
};

}

std::optional<Selection> read_selection(std::span<const std::uint8_t> bytes) {
    return read_selection(&bytes, [](void* source, std::span<std::uint8_t> output) noexcept {
        auto& remaining = *static_cast<std::span<const std::uint8_t>*>(source);
        if (output.size() > remaining.size()) return false;
        std::memcpy(output.data(), remaining.data(), output.size());
        remaining = remaining.subspan(output.size());
        return true;
    });
}

std::optional<Selection> read_selection(void* source, ReadPrefix read) {
    Reader reader(source, read);
    std::wstring title;
    constexpr std::wstring_view version = L"00.2024.06.2000";
    if (!reader.marker(0x16) || !reader.marker(0x42) || !reader.string(&title) ||
        title.find(version) == title.npos || !reader.skip(4 + 16 + 4 + 29 + 1))
        return std::nullopt;
    for (unsigned seat = 0; seat < 8; ++seat)
        if (!reader.seat()) return std::nullopt;
    Selection selection;
    if (!reader.id(selection.scenario) ||
        !reader.string(&selection.scenario_script) || !reader.string(&selection.scenario_path) ||
        !reader.string(&selection.scenario.directory) || !reader.id(selection.game) ||
        !reader.string(&selection.game.directory))
        return std::nullopt;
    return selection;
}

}
