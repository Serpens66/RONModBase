#include "replay_selection.hpp"

#include "selection_call.hpp"

#include <string_view>
#include <utility>
#include <windows.h>

namespace rf::replay_selection {
namespace {

constexpr char feature[] = "replay_archive";
constexpr unsigned load_rva = 0x5de00;
constexpr unsigned compare_rva = 0x61f140;
constexpr unsigned check_ext_rva = 0x61bce0;
constexpr unsigned remove_ext_rva = 0x61ce50;
constexpr unsigned reinit_rva = 0x616120;
constexpr std::wstring_view archive_suffix = L".ronreplay";

struct NativeString {
    std::uintptr_t data;
    std::uint16_t constant_length;
    std::uint16_t offset;
    std::uint16_t length;
    std::uint8_t flags;
    std::uint8_t module;
    std::uint32_t hash;
    std::uint32_t insensitive_hash;
};
static_assert(sizeof(NativeString) == 20);

std::uintptr_t image;
thread_local bool replay_dialog;

std::wstring_view string_view(const NativeString& name) noexcept {
    if (!name.data || !name.length) return {};
    const auto text = name.flags & 1 ? reinterpret_cast<const wchar_t*>(name.data)
                                     : *reinterpret_cast<const wchar_t* const*>(name.data);
    return text ? std::wstring_view(text + name.offset, name.length) : std::wstring_view{};
}

bool equals_ignore_case(std::wstring_view value, std::wstring_view expected) noexcept {
    if (value.size() != expected.size()) return false;
    const auto length = static_cast<int>(expected.size());
    return CompareStringOrdinal(value.data(), length, expected.data(), length, TRUE) == CSTR_EQUAL;
}

bool archive_name(const NativeString& name) noexcept {
    const auto value = string_view(name);
    return value.size() >= archive_suffix.size() &&
        equals_ignore_case(value.substr(value.size() - archive_suffix.size()), archive_suffix);
}

struct ReplayDialog {
    bool previous{std::exchange(replay_dialog, true)};
    ~ReplayDialog() { replay_dialog = previous; }
};

NativeString* __fastcall choose(void* dialog, void*, NativeString* result, const NativeString* title,
                                const NativeString* directory, const NativeString* extensions, int first, int second) {
    // LoadWin uses its original extension argument to select localized help.
    const ReplayDialog scope;
    using Native = NativeString* (__thiscall *)(void*, NativeString*, const NativeString*, const NativeString*,
                                               const NativeString*, int, int);
    return reinterpret_cast<Native>(image + load_rva)(dialog, result, title, directory, extensions, first, second);
}

bool __fastcall match_list_extension(const NativeString* extension, void*, const NativeString* filter) noexcept {
    // The native replay filter is one token. Its delimiter is empty in EE 2024.
    if (replay_dialog && equals_ignore_case(string_view(*extension), archive_suffix.substr(1))) return true;
    using Native = bool (__thiscall *)(const NativeString*, const NativeString*);
    return reinterpret_cast<Native>(image + compare_rva)(extension, filter);
}

int __fastcall keep_archive_label(NativeString* name, void*, int length, int mode) noexcept {
    if (replay_dialog && archive_name(*name)) return 0;
    using Native = int (__thiscall *)(NativeString*, int, int);
    return reinterpret_cast<Native>(image + reinit_rva)(name, length, mode);
}

int __fastcall keep_archive_extension(NativeString* name, void*, const NativeString* extensions, int append) noexcept {
    if (replay_dialog && archive_name(*name)) return 1;
    using Native = int (__thiscall *)(NativeString*, const NativeString*, int);
    return reinterpret_cast<Native>(image + check_ext_rva)(name, extensions, append);
}

NativeString* __fastcall keep_archive_lookup_name(NativeString* name, void*) noexcept {
    if (replay_dialog && archive_name(*name)) return name;
    using Native = NativeString* (__thiscall *)(NativeString*);
    return reinterpret_cast<Native>(image + remove_ext_rva)(name);
}

HookRequest replace_call(const char* name, unsigned site, unsigned original, std::uintptr_t entry) {
    return {name, site, selection_call::bytes(image + site, image + original), HookKind::bytes, nullptr,
            nullptr, feature, "ronmodbase", selection_call::bytes(image + site, entry)};
}

}

std::vector<HookRequest> plans(std::uintptr_t base) {
    image = base;
    std::vector<HookRequest> result{
        replace_call("scope native replay chooser", 0x552965, load_rva, reinterpret_cast<std::uintptr_t>(choose)),
        replace_call("list replay archive extension", 0x43c7df, compare_rva, reinterpret_cast<std::uintptr_t>(match_list_extension)),
        replace_call("distinguish archive and stock replay labels", 0x43c8af, reinit_rva,
                     reinterpret_cast<std::uintptr_t>(keep_archive_label)),
    };
    for (const auto site : {0x43ded0u, 0x43e35bu, 0x43e4bau, 0x43e5cfu, 0x43e7ebu, 0x43e967u})
        result.push_back(replace_call("preserve full replay archive extension", site, check_ext_rva,
                                      reinterpret_cast<std::uintptr_t>(keep_archive_extension)));
    for (const auto site : {0x43ded8u, 0x43e363u, 0x43e7f3u})
        result.push_back(replace_call("look up the full replay archive label", site, remove_ext_rva,
                                      reinterpret_cast<std::uintptr_t>(keep_archive_lookup_name)));
    return result;
}

}
