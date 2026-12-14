#include "tooltip_city_help.hpp"
#include "tooltip_game.hpp"
#include <windows.h>
#include <array>
#include <cstddef>
#include <cstring>

namespace rf::tooltip_game {
namespace {
constexpr std::uintptr_t city_upgrade_help_return = 0x4bfc87;

// StringList::parse reads just the entry count and pointer table. It changes
// the referenced strings in place, without touching the list's metadata.
struct ListWindow {
    std::uint32_t unused_vtable{};
    std::int32_t count{};
    std::array<std::byte, 8> unused_before_entries{};
    void* const* entries{};
    std::array<std::byte, 12> unused_tail{};
};
static_assert(sizeof(ListWindow) == 32 && offsetof(ListWindow, count) == 4 &&
              offsetof(ListWindow, entries) == 16);

template<class Value>
Value read_field(const void* object, std::size_t offset) noexcept {
    Value value;
    std::memcpy(&value, static_cast<const std::byte*>(object) + offset, sizeof(value));
    return value;
}

bool same_key(std::wstring_view left, std::wstring_view right) noexcept {
    return left.size() == right.size() && CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
        right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}
}

std::wstring_view city_upgrade_help_key(std::uintptr_t caller_rva, std::wstring_view native_key) noexcept {
    if (caller_rva != city_upgrade_help_return) return {};
    constexpr std::wstring_view category = L"BUILDINGS/";
    for (const std::wstring_view key : {L"BUILDINGS/CITYBUILD", L"BUILDINGS/METROPOLISBUILD"}) {
        if (same_key(native_key, key.substr(category.size())) || same_key(native_key, key)) return key;
    }
    return {};
}

std::int32_t help_list_size(const void* list) noexcept {
    return list ? read_field<std::int32_t>(list, offsetof(ListWindow, count)) : -1;
}

void parse_help_suffix(std::wstring_view key, void* list, std::int32_t first, NativeParseList parse) {
    if (first < 0 || first >= help_list_size(list) || !parse) return;
    struct Context {
        void* list;
        std::int32_t first;
        NativeParseList parse;
    } context{list, first, parse};
    with_values(key, false, &context, [](void* opaque) {
        const auto& request = *static_cast<const Context*>(opaque);
        const auto count = help_list_size(request.list);
        if (request.first >= count) return;
        // The native load can grow the pointer table, so borrow it only after
        // the append and after provider callbacks have returned.
        const auto entries = read_field<void* const*>(request.list, offsetof(ListWindow, entries));
        if (!entries) return;
        ListWindow suffix;
        suffix.count = count - request.first;
        suffix.entries = entries + request.first;
        request.parse(&suffix);
    });
}
}
