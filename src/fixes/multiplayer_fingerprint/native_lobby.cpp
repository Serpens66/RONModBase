#include "native_lobby.hpp"

#include <windows.h>
#include <algorithm>
#include <array>
#include <climits>
#include <cstddef>
#include <stdexcept>
#include <utility>
#include <vector>

namespace rf::multiplayer_fingerprint {
namespace {
namespace fs = std::filesystem;

void read_native(std::uint32_t address, void* output, std::size_t bytes) {
    SIZE_T size{};
    if (!address || bytes > UINT32_MAX - address ||
        !ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address),
                           output, bytes, &size) || size != bytes)
        throw std::runtime_error("Cannot read the native mod registry");
}

template<class T>
T read_native(std::uint32_t address, std::uint32_t offset = 0) {
    if (offset > UINT32_MAX - address) throw std::runtime_error("Invalid native mod registry address");
    T value{};
    read_native(address + offset, &value, sizeof(value));
    return value;
}

template<class T, std::size_t N>
T native_procedure(std::uint32_t rise, std::uint32_t rva, const std::array<std::uint8_t, N>& guard) {
    const auto at = read_native<std::array<std::uint8_t, N>>(rise, rva);
    if (at != guard) throw std::runtime_error("Unexpected native lobby helper bytes");
    return reinterpret_cast<T>(rise + rva);
}

struct PackageList {
    std::uint32_t head;
    std::uint32_t count;
};
struct PackageNode {
    std::uint32_t next;
    std::uint32_t prev;
    std::uint32_t package;
};
struct SkyString {
    std::uint32_t data;
    std::uint32_t narrow;
    std::uint32_t length;
    std::uint32_t capacity;
};
struct SkyStringList {
    std::uint32_t strings;
    std::uint32_t symbols;
    std::uint32_t count;
    std::uint32_t capacity;
    std::uint32_t text_buffer_size;
};
static_assert(sizeof(PackageList) == 8 && sizeof(PackageNode) == 12 && sizeof(SkyString) == 16);
static_assert(sizeof(SkyStringList) == 20 && offsetof(SkyStringList, count) == 8);
static_assert(sizeof(wchar_t) == 2 && sizeof(void*) == 4);

std::wstring normal_path(fs::path path) {
    path = path.lexically_normal().make_preferred();
    while (path.has_relative_path() && path.filename().empty()) path = path.parent_path();
    auto text = path.wstring();
    if (text.starts_with(L"\\\\?\\UNC\\")) text.replace(0, 8, L"\\\\");
    else if (text.starts_with(L"\\\\?\\")) text.erase(0, 4);
    return text;
}

bool same_path(std::wstring_view left, std::wstring_view right) {
    return left.size() == right.size() && left.size() <= INT_MAX &&
        CompareStringOrdinal(left.data(), static_cast<int>(left.size()), right.data(),
                             static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

template<std::size_t N>
bool has_asset(std::uint32_t package, std::uint32_t category, const wchar_t (&name)[N]) {
    const auto list = read_native<SkyStringList>(package, category);
    if (list.count > list.capacity || list.count > 65536 || (list.count && !list.strings))
        throw std::runtime_error("Invalid native mod category");
    for (std::uint32_t i = 0; i < list.count; ++i) {
        const auto entry = read_native<SkyString>(list.strings, i * sizeof(SkyString));
        if (entry.length != N - 1) continue;
        std::array<wchar_t, N - 1> entry_name{};
        read_native(entry.data, entry_name.data(), sizeof(entry_name));
        if (same_path({entry_name.data(), entry_name.size()}, {name, N - 1})) return true;
    }
    return false;
}

bool is_dropdown(std::uint32_t package, bool additive_mods) {
    // Both classifiers use the registered category lists. Read those lists
    // directly so the order projection composes with the additive hook.
    constexpr auto root = 0x10u;
    constexpr auto data = 0x60u;
    if (has_asset(package, root, L"info.xml")) return true;
    return additive_mods && has_asset(package, root, L"ronfixes-info.xml") &&
        has_asset(package, data, L"rules.patch.xml");
}

std::wstring package_root(std::uint32_t package, const fs::path& game) {
    const auto storage = read_native<std::uint32_t>(package, 0x140);
    if (storage != 0 && storage != 7) return {};
    const auto directory = read_native<SkyString>(package, 0x124);
    if (!directory.length) return {};
    if (directory.length >= 32767)
        throw std::runtime_error("Invalid native mod directory length");
    std::wstring path(directory.length, L'\0');
    read_native(directory.data, path.data(), path.size() * sizeof(wchar_t));
    if (path.find(L'\0') != std::wstring::npos)
        throw std::runtime_error("Invalid native mod directory");
    const fs::path folder(path);
    if (storage == 0 && folder.is_absolute()) return normal_path(folder);
    if (storage == 7 && !folder.has_root_path() && !folder.has_parent_path() &&
        folder != L"." && folder != L"..") return normal_path(game / L"mods" / folder);
    return {};
}

struct Registration {
    std::string_view id;
    std::wstring path;
    std::string_view state = "unregistered";
};
}

void lobby_notice(std::uint32_t rise, std::wstring_view text) {
    if (text.empty()) return;
    using CreateString = void* (__thiscall*)(void*, const wchar_t*, int);
    using CloseString = void (__thiscall*)(void*);
    using AddString = int (__thiscall*)(void*, const void*, const void*, int, int, int);
    const auto create = native_procedure<CreateString>(rise, 0x61f0d0,
        std::array<std::uint8_t, 4>{0x55, 0x8b, 0xec, 0xa0});
    const auto close = native_procedure<CloseString>(rise, 0x61cf40,
        std::array<std::uint8_t, 6>{0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf8});
    const auto add = native_procedure<AddString>(rise, 0x629420,
        std::array<std::uint8_t, 7>{0x55, 0x8b, 0xec, 0x56, 0x8b, 0xf1, 0x57});
    const std::wstring terminated(text);
    alignas(4) std::array<std::uint8_t, 20> string{};
    create(string.data(), terminated.c_str(), 0);
    struct Release {
        CloseString close;
        void* string;
        ~Release() { close(string); }
    } release{close, string.data()};
    // SetupWin's StringBox uses the GameSpy staging list. The arguments
    // reproduce the native local MESSAGE_SYSTEM insertion into that list.
    constexpr std::uint32_t staging_chat = 0xab6c80 + 0x3fd0 + 0x7c4;
    static_cast<void>(add(reinterpret_cast<void*>(rise + staging_chat), string.data(),
                          reinterpret_cast<const void*>(rise + 0xab437c), 1, 1, 0));
}

std::string effective_package_order(std::uint32_t rise, const fs::path& game,
                                    std::span<const DeclaredPackage> packages, bool additive_mods) {
    if (packages.empty()) return {};
    const auto game_root = same_path(game.extension().wstring(), L".exe") ? game.parent_path() : game;
    std::vector<Registration> registrations;
    registrations.reserve(packages.size());
    for (const auto& package : packages) {
        auto path = normal_path(package.root);
        if (path.empty() || package.id.empty() || package.id.find_first_of("\t\r\n") != std::string::npos ||
            std::ranges::any_of(registrations, [&](const auto& entry) {
                return entry.id == package.id || same_path(entry.path, path);
            }))
            throw std::runtime_error("Ambiguous declared mod registry");
        registrations.push_back({package.id, std::move(path)});
    }

    constexpr std::uint32_t registry = 0xad6760;
    const auto list = read_native<PackageList>(rise, registry);
    // Limit traversal if the native list metadata is corrupt.
    if (!list.head || list.count > 65536) throw std::runtime_error("Invalid native mod registry");
    const auto head = read_native<PackageNode>(list.head);
    auto previous = list.head;
    auto node = head.next;
    std::string order;
    for (std::uint32_t i = 0; i < list.count; ++i) {
        if (!node || node == list.head) throw std::runtime_error("Incomplete native mod registry");
        const auto entry = read_native<PackageNode>(node);
        if (!entry.package || entry.prev != previous) throw std::runtime_error("Invalid native mod registry link");
        previous = node;
        node = entry.next;

        const auto folder = package_root(entry.package, game_root);
        if (folder.empty()) continue;
        const auto found = std::ranges::find_if(registrations, [&](const auto& item) {
            return same_path(item.path, folder);
        });
        if (found == registrations.end()) continue;
        if (found->state != "unregistered") throw std::runtime_error("Duplicate native mod package");
        const auto enabled = read_native<std::uint8_t>(entry.package, 0x150);
        const auto active = read_native<std::uint8_t>(entry.package, 0x151);
        if (enabled > 1 || active > 1) throw std::runtime_error("Invalid native mod eligibility");
        const bool selected_from_dropdown = is_dropdown(entry.package, additive_mods);
        if (!enabled) found->state = selected_from_dropdown ? "dropdown-disabled" : "overlay-disabled";
        else if (!selected_from_dropdown) found->state = "overlay-eligible";
        else found->state = active ? "dropdown-active" : "dropdown-available";
        if (enabled && (!selected_from_dropdown || active)) {
            order.append(found->id);
            order.push_back('\n');
        }
    }
    const auto current = read_native<PackageList>(rise, registry);
    if (node != list.head || previous != head.prev || current.head != list.head || current.count != list.count)
        throw std::runtime_error("Native mod registry changed during inspection");

    std::ranges::sort(registrations, {}, &Registration::id);
    std::string result = "resolver-v1\neligible-order\n" + order + "registration\n";
    for (const auto& package : registrations) {
        result.append(package.id);
        result.push_back('\t');
        result.append(package.state);
        result.push_back('\n');
    }
    return result;
}
}
