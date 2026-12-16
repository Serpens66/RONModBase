#include "native_lobby.hpp"
#include "core/module.hpp"
#include "core/platform.hpp"

#include <windows.h>
#include <intrin.h>
#include <algorithm>
#include <array>
#include <climits>
#include <cstddef>
#include <mutex>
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

using CreateString = void* (__thiscall*)(void*, const wchar_t*, int);
using CloseString = void (__thiscall*)(void*);
using AssignString = void* (__thiscall*)(void*, const void*);

struct QuickmatchNotice {
    std::mutex lock;
    std::vector<std::wstring> lines;
    std::uint64_t started{};
    std::uint64_t expires{};
    std::uint32_t rise{};
    CreateString create{};
    CloseString close{};
    AssignString assign{};
};

QuickmatchNotice quickmatch_notice;
constexpr std::uint64_t quickmatch_line_ms = 2500;
constexpr std::size_t quickmatch_path_width = 28;

struct ReleaseString {
    CloseString close;
    void* string;
    ~ReleaseString() { close(string); }
};

void draw_quickmatch_notice(safetyhook::Context& context) noexcept {
    const auto error = GetLastError();
    alignas(16) std::array<unsigned char, 512> floating;
    _fxsave(floating.data());
    try {
        auto& notice = quickmatch_notice;
        std::wstring text;
        {
            std::scoped_lock lock(notice.lock);
            const auto now = GetTickCount64();
            // Vanilla draws the cancelling state once before closing the search.
            if (context.edi == notice.rise + 0xa8c590 &&
                read_native<std::uint32_t>(context.edi, 0x4e0) == 10) {
                notice.lines.clear();
                notice.expires = 0;
            }
            if (now < notice.expires && !notice.lines.empty()) {
                const auto line = ((now - notice.started) / quickmatch_line_ms) % notice.lines.size();
                text = notice.lines[static_cast<std::size_t>(line)];
            }
        }
        // Draw owns both the initialized local String and its arguments. The
        // engine closes its String through its usual success and unwind paths.
        if (!text.empty() && context.edi == notice.rise + 0xa8c590 && context.ebp >= 0x20 &&
            context.esp && context.esp <= UINT32_MAX - 8) {
            const auto target = context.ebp - 0x20;
            if (read_native<std::uint32_t>(context.esp) == target) {
                alignas(4) std::array<std::uint8_t, 20> string{};
                notice.create(string.data(), text.c_str(), 0);
                const ReleaseString release{notice.close, string.data()};
                notice.assign(reinterpret_cast<void*>(target), string.data());
                // Buffer::write_cent_l takes the current String length by value.
                *reinterpret_cast<std::uint32_t*>(context.esp + 8) = read_native<std::uint16_t>(target, 8);
            }
        }
    } catch (...) {
        // Leave the native draw path usable if the optional status is unavailable.
    }
    _fxrstor(floating.data());
    SetLastError(error);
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

std::wstring install_directory(std::uint32_t package) {
    const auto directory = read_native<SkyString>(package, 0x124);
    if (!directory.length) return {};
    if (directory.length >= 32767)
        throw std::runtime_error("Invalid native mod directory length");
    std::wstring path(directory.length, L'\0');
    read_native(directory.data, path.data(), path.size() * sizeof(wchar_t));
    if (path.find(L'\0') != std::wstring::npos)
        throw std::runtime_error("Invalid native mod directory");
    return path;
}

constexpr std::uint32_t local_storage = 7;

std::wstring package_root(const std::wstring& directory, std::uint32_t storage, const fs::path& game) {
    if (directory.empty()) return {};
    const fs::path folder(directory);
    if (storage == 0 && folder.is_absolute()) return normal_path(folder);
    if (storage == local_storage && !folder.has_root_path() && !folder.has_parent_path() &&
        folder != L"." && folder != L"..") return normal_path(game / L"mods" / folder);
    return {};
}

struct NativePackage {
    std::uint32_t address;
    std::uint32_t storage;
    bool enabled;
    bool active;
    bool dropdown;
    std::uint64_t workshop;
    std::uint64_t native_workshop;
    std::wstring directory;
    std::wstring root;
};

fs::path game_directory(const fs::path& game) {
    return same_path(game.extension().wstring(), L".exe") ? game.parent_path() : game;
}

std::vector<NativePackage> read_packages(std::uint32_t rise, const fs::path& game_root,
                                         bool additive_mods, bool inspect_install_names) {
    constexpr std::uint32_t registry = 0xad6760;
    const auto list = read_native<PackageList>(rise, registry);
    if (!list.head || list.count > 65536) throw std::runtime_error("Invalid native mod registry");
    const auto head = read_native<PackageNode>(list.head);
    auto previous = list.head;
    auto node = head.next;
    std::vector<NativePackage> packages;
    packages.reserve(list.count);
    for (std::uint32_t i = 0; i < list.count; ++i) {
        if (!node || node == list.head) throw std::runtime_error("Incomplete native mod registry");
        const auto entry = read_native<PackageNode>(node);
        if (!entry.package || entry.prev != previous) throw std::runtime_error("Invalid native mod registry link");
        previous = node;
        node = entry.next;
        const auto enabled = read_native<std::uint8_t>(entry.package, 0x150);
        const auto active = read_native<std::uint8_t>(entry.package, 0x151);
        if (enabled > 1 || active > 1) throw std::runtime_error("Invalid native mod eligibility");
        const auto storage = read_native<std::uint32_t>(entry.package, 0x140);
        // Both native Workshop lookups exclude MYMODS when selecting by ID.
        const auto native_workshop = read_native<std::uint64_t>(entry.package, 8);
        const auto workshop = storage == local_storage ? 0 : native_workshop;
        const bool resolve_root = storage == 0 || storage == local_storage;
        auto directory = (inspect_install_names || resolve_root) ? install_directory(entry.package) : std::wstring{};
        auto root = resolve_root ? package_root(directory, storage, game_root) : std::wstring{};
        packages.push_back({entry.package, storage, enabled != 0, active != 0, is_dropdown(entry.package, additive_mods),
                            workshop, native_workshop, std::move(directory), std::move(root)});
    }
    const auto current = read_native<PackageList>(rise, registry);
    if (node != list.head || previous != head.prev || current.head != list.head || current.count != list.count)
        throw std::runtime_error("Native mod registry changed during inspection");
    return packages;
}

struct Registration {
    std::string_view id;
    std::wstring path;
    std::string_view state = "unregistered";
};
}

void lobby_notice(std::uint32_t rise, std::wstring_view text) {
    if (text.empty()) return;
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
    const ReleaseString release{close, string.data()};
    // SetupWin's StringBox uses the GameSpy staging list. The arguments
    // reproduce the native local MESSAGE_SYSTEM insertion into that list.
    constexpr std::uint32_t staging_chat = 0xab6c80 + 0x3fd0 + 0x7c4;
    static_cast<void>(add(reinterpret_cast<void*>(rise + staging_chat), string.data(),
                          reinterpret_cast<const void*>(rise + 0xab437c), 1, 1, 0));
}

HookRequest quickmatch_notice_hook(std::uint32_t rise) {
    auto& notice = quickmatch_notice;
    notice.rise = rise;
    notice.create = native_procedure<CreateString>(rise, 0x61f0d0,
        std::array<std::uint8_t, 4>{0x55, 0x8b, 0xec, 0xa0});
    notice.close = native_procedure<CloseString>(rise, 0x61cf40,
        std::array<std::uint8_t, 6>{0x55, 0x8b, 0xec, 0x83, 0xe4, 0xf8});
    notice.assign = native_procedure<AssignString>(rise, 0x61eeb0,
        std::array<std::uint8_t, 8>{0x55, 0x8b, 0xec, 0x56, 0x57, 0x8b, 0x7d, 0x08});
    set_quickmatch_notice({});
    return {"fingerprint_quickmatch_notice", 0x57a0e4, {0xe8, 0x67, 0x57, 0xb9, 0xff},
            HookKind::mid_hook, reinterpret_cast<void*>(draw_quickmatch_notice)};
}

void set_quickmatch_notice(std::wstring text, std::wstring_view log_path) {
    // The search has one common text rectangle. Use short numbered parts for
    // long paths without stripping their directory or breaking a UTF-16 pair.
    std::vector<std::wstring> lines;
    if (!text.empty()) {
        if (text.size() > 55) {
            const auto last = text[51];
            text.resize(last >= 0xd800 && last <= 0xdbff ? 51 : 52);
            text += L"...";
        }
        lines.push_back(std::move(text));
        // The legacy search may close before it can show every path segment.
        // Show the exact launcher log filename immediately after the reason.
        if (const auto filename = fs::path(log_path).filename().wstring(); !filename.empty() && filename.size() <= 50)
            lines.push_back(L"Log: " + filename);
        std::vector<std::wstring_view> path_parts;
        while (!log_path.empty()) {
            auto count = (std::min)(quickmatch_path_width, log_path.size());
            const auto last = log_path[count - 1];
            if (count < log_path.size() && last >= 0xd800 && last <= 0xdbff) --count;
            path_parts.push_back(log_path.substr(0, count));
            log_path.remove_prefix(count);
        }
        for (std::size_t i = 0; i < path_parts.size(); ++i) {
            auto line = std::wstring(L"Log ");
            if (path_parts.size() > 1)
                line += std::to_wstring(i + 1) + L"/" + std::to_wstring(path_parts.size()) + L" ";
            line.append(path_parts[i]);
            lines.push_back(std::move(line));
        }
    }

    auto& notice = quickmatch_notice;
    const auto now = GetTickCount64();
    std::scoped_lock lock(notice.lock);
    const auto cycle = quickmatch_line_ms * static_cast<std::uint64_t>(lines.size());
    if (now < notice.expires && lines == notice.lines) return;
    notice.started = now;
    notice.expires = lines.empty() ? 0 : now + (std::max)(std::uint64_t{12000}, cycle * 2);
    notice.lines = std::move(lines);
}

namespace {

PackageProjection project_registered_packages(std::span<const NativePackage> registered,
                                              std::span<const DeclaredPackage> packages,
                                              std::uint64_t game_mod, std::uint64_t scenario_mod) {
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

    PackageProjection result;
    unsigned game_matches{}, scenario_matches{};
    for (const auto& entry : registered) {
        const auto enabled = entry.enabled;
        const auto dropdown = entry.dropdown;
        const auto workshop = entry.workshop;
        const auto& folder = entry.root;
        const bool requested_game = workshop && workshop == game_mod;
        const bool requested_scenario = workshop && workshop == scenario_mod;
        const bool selected = requested_game || requested_scenario;
        const bool eligible = enabled && (!dropdown || entry.active || selected);
        if (selected && (!eligible || (requested_game && !dropdown)))
            throw std::runtime_error("Selected Workshop package is disabled or has the wrong type: " + std::to_string(workshop));
        if (eligible) {
            if (folder.empty() || std::ranges::any_of(result.active, [&](const auto& package) {
                    return same_path(package.root.native(), folder);
                })) throw std::runtime_error("Unresolved or duplicate active native mod package");
            result.active.push_back({folder, workshop});
            result.active_registrations.push_back(entry.address);
        }
        game_matches += requested_game;
        scenario_matches += requested_scenario;

        if (folder.empty()) continue;
        const auto found = std::ranges::find_if(registrations, [&](const auto& item) {
            return same_path(item.path, folder);
        });
        if (found == registrations.end()) continue;
        if (found->state != "unregistered") throw std::runtime_error("Duplicate native mod package");
        if (!enabled) found->state = dropdown ? "dropdown-disabled" : "overlay-disabled";
        else if (!dropdown) found->state = "overlay-eligible";
        else found->state = eligible ? "dropdown-active" : "dropdown-available";
    }
    if ((game_mod && game_matches != 1) || (scenario_mod && scenario_matches != 1))
        throw std::runtime_error("Selected Workshop package is missing or ambiguous: " +
                                 std::to_string(game_matches != 1 && game_mod ? game_mod : scenario_mod));

    std::ranges::sort(registrations, {}, &Registration::id);
    result.registration = "resolver-v2\nregistration\n";
    for (const auto& package : registrations) {
        result.registration.append(package.id);
        result.registration.push_back('\t');
        result.registration.append(package.state);
        result.registration.push_back('\n');
    }
    return result;
}

NativePackage* resolve_replay_package(std::uint32_t rise, const fs::path& game_root,
                                      std::span<NativePackage> packages,
                                      const replay_header::PackageSelection& selection, bool game_mod) {
    using CompareInstallName = int (__cdecl *)(const wchar_t*, const wchar_t*, std::size_t);
    const bool local_game = game_mod && selection.id == replay_header::PackageSelection::local_id;
    const auto compare_install_name = local_game ? read_native<CompareInstallName>(rise, 0x6c566c) : nullptr;
    if (local_game && !compare_install_name)
        throw std::runtime_error("Native replay install-name comparator unavailable");
    if (!selection.id) return nullptr;
    const bool local = selection.id == replay_header::PackageSelection::local_id;
    if (local && selection.directory.empty())
        throw std::runtime_error("A replay local package is missing its directory");
    // GameInfo resolves a local game mod by its native installation name.
    // For a local scenario it passes the saved directory to the file
    // resolver. Here that path can only identify a registered local root.
    std::wstring scenario_root;
    if (local && !game_mod) {
        const fs::path path(selection.directory);
        if (path.has_root_path() && !path.is_absolute())
            throw std::runtime_error("The replay scenario has an unresolved rooted directory");
        scenario_root = normal_path(game_root / path);
    }
    NativePackage* match{};
    const auto matches = [&](const NativePackage& entry) {
        if (!local) return entry.workshop == selection.id;
        if (game_mod)
            return selection.directory.size() == entry.directory.size() &&
                   compare_install_name(selection.directory.c_str(), entry.directory.c_str(),
                                        entry.directory.size()) == 0;
        return entry.storage == local_storage && same_path(scenario_root, entry.root);
    };
    for (auto& entry : packages) {
        if (!matches(entry)) continue;
        if (match) throw std::runtime_error("Replay package matches multiple native registrations");
        match = &entry;
    }
    if (!match || !match->enabled || match->root.empty() || (local && match->storage != local_storage) ||
        (game_mod && !match->dropdown))
        throw std::runtime_error("Replay package is missing, disabled or has the wrong type");
    return match;
}

std::optional<mods::ActivePackage> active_package(const NativePackage* entry) {
    if (!entry) return std::nullopt;
    return mods::ActivePackage{entry->root, entry->workshop};
}

}

PackageProjection project_packages(std::uint32_t rise, const fs::path& game,
                                   std::span<const DeclaredPackage> packages, std::uint64_t game_mod,
                                   std::uint64_t scenario_mod, bool additive_mods) {
    return project_registered_packages(read_packages(rise, game_directory(game), additive_mods, false),
                                       packages, game_mod, scenario_mod);
}

std::string current_gameplay_fingerprint(std::uint32_t rise, const mods::GameplayInventory& inventory,
                                         const mods::ActiveXmlLoader& loader, bool additive_mods) {
    const auto projection = project_packages(rise, loader.game_root, inventory.packages, 0, 0, additive_mods);
    const auto active = mods::active_packages_fingerprint(projection.active, nullptr, &loader);
    return mods::effective_gameplay_fingerprint(inventory, projection.registration, active);
}

ReplayPackages resolve_replay_packages(std::uint32_t rise, const fs::path& game,
                                       const replay_header::Selection& recorded, bool additive_mods) {
    if (!recorded.game.id && !recorded.scenario.id) return {};
    const auto root = game_directory(game);
    auto registered = read_packages(rise, root, additive_mods,
                                    recorded.game.id == replay_header::PackageSelection::local_id);
    return {active_package(resolve_replay_package(rise, root, registered, recorded.game, true)),
            active_package(resolve_replay_package(rise, root, registered, recorded.scenario, false))};
}

ReplayPackageProjection project_replay_packages(std::uint32_t rise, const fs::path& game,
                                               std::span<const DeclaredPackage> packages,
                                               const replay_header::Selection& recorded, bool additive_mods) {
    const auto root = game_directory(game);
    auto registered = read_packages(rise, root, additive_mods,
                                    recorded.game.id == replay_header::PackageSelection::local_id);
    const auto selected = resolve_replay_package(rise, root, registered, recorded.game, true);
    const auto scenario = resolve_replay_package(rise, root, registered, recorded.scenario, false);
    const auto previous = std::ranges::find_if(registered, [](const auto& entry) {
        return entry.dropdown && entry.active;
    });
    // The native header compares the raw Workshop fields, including MYMODS.
    // Unload checks live state before it clears the first active dropdown.
    if (previous != registered.end() && (!selected || previous->native_workshop != selected->native_workshop)) {
        const auto live_game = read_native<std::uint32_t>(rise, 0x8061ec);
        constexpr unsigned unload_flags = 0x823;
        constexpr unsigned xml_mod_path_length = 0xab4aac + 8;
        if (!(read_native<std::uint8_t>(live_game, unload_flags) & 0x10) &&
            read_native<std::uint16_t>(rise, xml_mod_path_length))
            previous->active = false;
    }
    if (selected) selected->active = true;
    return {{active_package(selected), active_package(scenario)},
            project_registered_packages(registered, packages, 0, 0)};
}

PackageProjection project_load_packages(std::uint32_t rise, const fs::path& game,
    const replay_header::Selection& saved, bool legacy, bool additive_mods) {
    if (legacy) return project_packages(rise,game,{},0,0,additive_mods);
    return project_replay_packages(rise,game,{},saved,additive_mods).effective;
}

std::string replay_packages_fingerprint(const ReplayPackages& packages, const mods::ActiveXmlLoader& loader) {
    std::string material = "RONModBase replay selected packages v1\n";
    for (const auto* package : {&packages.game, &packages.scenario}) {
        if (*package) material += mods::selected_package_fingerprint(**package, loader);
        material += '\n';
    }
    return rf::sha256({reinterpret_cast<const std::uint8_t*>(material.data()), material.size()});
}

}
