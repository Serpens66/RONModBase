#include "module.hpp"
#include "native_lobby.hpp"
#include "core/platform.hpp"
#include "game/ee2024/native_strings.hpp"
#include "mods/lobby_fingerprint.hpp"
#include "mods/lobby_start_agreement.hpp"
#include "mods/installed_packages.hpp"
#include "mods/session_snapshot.hpp"
#include <bcrypt.h>
#include <intrin.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <future>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace rf::multiplayer_fingerprint {
namespace {
namespace exchange = mods::lobby_fingerprint;
namespace agreement = mods::lobby_start_agreement;
namespace fs = std::filesystem;
using Lobby = void*;

struct Entity {
    const char* id;
    const char* type;
};
struct EntityName {
    std::string id;
    std::string type;
    std::string key() const { return type + ":" + id; }
    Entity native() const noexcept { return {id.c_str(), type.c_str()}; }
};
struct MemberUpdate {
    std::uint32_t count;
    const char* const* keys;
    const char* const* values;
};
static_assert(sizeof(Entity) == 8 && sizeof(MemberUpdate) == 12);

struct Sdk {
    HRESULT (__stdcall *lobby_id)(Lobby, const char**);
    HRESULT (__stdcall *owner)(Lobby, const Entity**);
    HRESULT (__stdcall *members)(Lobby, std::uint32_t*, const Entity**);
    HRESULT (__stdcall *member_status)(Lobby, const Entity*, std::uint32_t*);
    HRESULT (__stdcall *property)(Lobby, const Entity*, const char*, const char**);
    HRESULT (__stdcall *post)(Lobby, const Entity*, const void*, const MemberUpdate*, void*);
};

template<class T>
T procedure(HMODULE sdk, const char* name, std::uintptr_t rva) {
    const auto address = GetProcAddress(sdk, name);
    if (reinterpret_cast<std::uintptr_t>(address) != reinterpret_cast<std::uintptr_t>(sdk) + rva)
        throw std::runtime_error(std::string("Unexpected PlayFab binding for ") + name);
    return reinterpret_cast<T>(address);
}

std::string fresh_challenge() {
    std::array<unsigned char, 16> bytes{};
    if (BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        throw std::runtime_error("Cannot generate a lobby challenge");
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(bytes.size() * 2);
    for (auto byte : bytes) {
        result.push_back(digits[byte >> 4]);
        result.push_back(digits[byte & 15]);
    }
    return result;
}

std::string_view status_name(exchange::Status status) {
    switch (status) {
        case exchange::Status::pending: return "pending";
        case exchange::Status::mismatch: return "mismatch";
        case exchange::Status::matched: return "matched";
        case exchange::Status::advisory: return "unconfirmed";
        default: return "unknown";
    }
}

enum class Notice { none, waiting, missing, install_mismatch, session_mismatch, local_error, matched };

std::wstring_view notice_text(Notice notice) {
    const bool german = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_GERMAN;
    switch (notice) {
    case Notice::install_mismatch:
        return german ? L"RONModBase: Multiplayer-Mods unterscheiden sich. Gleiche die Versionen ab und starte RoN neu."
                      : L"RONModBase: Required multiplayer mods differ. Match the installed mod versions, restart the game and rejoin.";
    case Notice::session_mismatch:
        return german ? L"RONModBase: Die aktiven Multiplayer-Mods oder Zusatzdaten stimmen nicht überein. Vergleicht Auswahl und Ladereihenfolge."
                      : L"RONModBase: Active multiplayer mods or additional data differ. Compare the selection and load order.";
    case Notice::missing:
        return german ? L"RONModBase: Ein Spieler meldet keine RONModBase-Bestätigung. Start bleibt möglich."
                      : L"RONModBase: A player has not sent a RONModBase confirmation. You can still start.";
    case Notice::local_error:
        return german ? L"RONModBase: Die lokalen Multiplayer-Mods konnten nicht geprüft werden. Prüfe das Launcher-Protokoll."
                      : L"RONModBase: The local multiplayer mods could not be checked. See the launcher log.";
    case Notice::waiting:
        return german ? L"RONModBase prüft die Multiplayer-Mods." : L"RONModBase is checking multiplayer mods.";
    case Notice::matched:
        return german ? L"RONModBase hat die Multiplayer-Mods für diese Partie bestätigt."
                      : L"RONModBase confirmed multiplayer mods for this match.";
    default: return {};
    }
}
struct NativePlugin {
    std::string id;
    std::string version;
    fs::path path;
    std::string configuration;
};
struct LocalContent {
    std::string installed;
    std::string supplement;
    std::vector<DeclaredPackage> packages;
};

std::string hash_text(std::string_view text) {
    return sha256(std::span(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
}

void append_field(std::string& text, std::string_view value) {
    text += std::to_string(value.size());
    text.push_back(':');
    text.append(value);
}

LocalContent load_content(const fs::path& game, const fs::path& snapshot, std::vector<NativePlugin> natives) {
    const std::array local{game / L"mods"};
    auto inventory = mods::inspect_installed_packages(local, mods::steam_workshop_roots(game));
    LocalContent content;
    std::string declaration = "RONModBase required installation v2 " + inventory.network_sha256;
    std::ranges::sort(natives, {}, &NativePlugin::id);
    for (const auto& plugin : natives) {
        append_field(declaration, plugin.id);
        append_field(declaration, plugin.version);
        const auto digest = stable_file_sha256(plugin.path);
        declaration += digest;
        append_field(declaration, plugin.configuration);
        runtime_event("MPFINGERPRINT local DLL " + plugin.id + " " + plugin.version + " SHA256=" + digest);
    }
    content.installed = hash_text(declaration);
    for (const auto& package : inventory.packages) {
        if (package.metadata.network_mode == additive_mods::NetworkMode::networked) {
            content.packages.push_back({package.metadata.id, package.root.lexically_normal()});
            runtime_event("MPFINGERPRINT local package " + package.metadata.id + " SHA256=" + package.payload_sha256);
        }
    }
    if (fs::exists(snapshot)) content.supplement = mods::gameplay_fingerprint(mods::load_snapshot(snapshot));
    return content;
}

struct NativeEnvironment {
    alignas(16) unsigned char floating[512];
    DWORD last_error = GetLastError();
    NativeEnvironment() { _fxsave(floating); }
    ~NativeEnvironment() { _fxrstor(floating); SetLastError(last_error); }
};
struct Polling {
    bool& busy;
    explicit Polling(bool& flag) : busy(flag) { busy = true; }
    ~Polling() { busy = false; }
};

State* active{};

bool read_memory(std::uint32_t address, void* output, std::size_t size) noexcept {
    SIZE_T count{};
    return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address),
        output, size, &count) && count == size;
}

template<class T>
T read(std::uint32_t address) {
    T value{};
    if (!read_memory(address, &value, sizeof(value))) throw std::runtime_error("Unreadable multiplayer state");
    return value;
}

std::string setup_selection(std::uint32_t rise) {
    const auto connection = read<std::uint32_t>(rise + 0x80622c);
    if (!connection) return {};
    const auto mod = read<std::array<char, 8>>(connection + 0xa3e);
    const auto scenario = read<std::array<char, 8>>(connection + 0xa7f);
    const auto save = read<std::array<wchar_t, 260>>(connection + 0x37a);
    std::string selection(mod.data(), mod.size());
    selection.append(scenario.data(), scenario.size());
    selection += utf8(std::wstring_view(save.data(), wcsnlen_s(save.data(), save.size())));
    selection.push_back('\0');
    return selection;
}

std::string player_id(std::uint32_t address) {
    auto wide = ee2024::read_native_string<wchar_t>(address, read_memory, 512);
    if (!wide) throw std::runtime_error("Unreadable native player ID");
    return utf8(*wide);
}

struct NativeRoster {
    std::map<std::string, bool> players; // Value indicates an observer.
    std::string local;
    std::string owner;
};

NativeRoster network_roster(std::uint32_t rise, std::uint32_t net, bool require_full = false) {
    const auto system = read<std::uint32_t>(rise + 0xa335c8);
    if (!net || !system || read<std::uint32_t>(system) != net + 0x7637c) return {};
    const auto count = read<std::uint32_t>(system + 4);
    const auto local = read<std::uint32_t>(system + 0x28);
    const auto owner = read<std::uint32_t>(system + 0x2c);
    if (!count || count > 8 || !local || !owner ||
        (require_full && count != read<std::uint32_t>(system + 0x2bc))) return {};

    NativeRoster roster;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto player = read<std::uint32_t>(system + 8 + i * 4);
        if (!player || read<std::uint32_t>(player) != net + 0x77c98) return {};
        auto id = player_id(player + 0x2c);
        const bool observer = (read<std::uint32_t>(player + 0x20) & 8u) != 0;
        if (id.empty()) return {};
        if (player == local) roster.local = id;
        if (player == owner) roster.owner = id;
        if (!roster.players.emplace(std::move(id), observer).second) return {};
    }
    if (roster.local.empty() || roster.owner.empty()) return {};
    return roster;
}

std::vector<std::string> native_humans(std::uint32_t rise, std::uint32_t net) {
    auto roster = network_roster(rise, net);
    if (roster.players.empty() || roster.local != roster.owner) return {};
    const auto connection = read<std::uint32_t>(rise + 0x80622c);
    if (!connection) return {};
    std::vector<std::string> humans;
    for (std::uint32_t i = 0; i < 8; ++i) {
        const auto slot = connection + i * 0x3b;
        if (read<std::uint8_t>(slot + 0x34) != 0) continue;
        auto id = player_id(slot);
        const auto player = roster.players.find(id);
        if (player == roster.players.end()) return {};
        if (!player->second) humans.push_back(std::move(id));
        roster.players.erase(player);
    }
    if (std::ranges::any_of(roster.players, [](const auto& member) { return !member.second; })) return {};
    return humans;
}
enum class AutomaticPath { quickmatch, legacy, countdown };
struct AutomaticAttempt {
    exchange::StartWindow window;
    exchange::Status status{exchange::Status::unknown};
    std::uint64_t next_read{};
    std::optional<exchange::StartDecision> last_decision;
};
}

struct State {
    Sdk sdk{};
    fs::path game;
    std::future<LocalContent> inspection;
    std::optional<LocalContent> content;
    bool inspection_failed{};
    bool additive_enabled{};
    std::uint32_t rise{}, proxy{}, net{};
    exchange::Exchange exchange;
    agreement::Agreement agreement;
    Lobby last_lobby{};
    std::string last_id;
    std::uint64_t round{}, next_read{}, next_post{};
    std::string last_post;
    std::atomic<DWORD> thread{};
    bool busy{};
    using Observed = std::tuple<exchange::Status, std::size_t, std::size_t, std::size_t>;
    std::optional<Observed> last_result;
    std::array<AutomaticAttempt, 3> automatic;
    std::map<std::string, std::uint64_t> unconfirmed;
    std::set<std::string> confirmed_peers;
    std::optional<exchange::Status> last_agreement;
    Notice notice{}, displayed{};
    std::uint32_t notice_window{};

    void reset(Lobby lobby) noexcept {
        last_lobby = lobby;
        last_id.clear();
        exchange.reset();
        agreement.reset();
        last_result.reset();
        next_read = next_post = 0;
        automatic = {};
        unconfirmed.clear();
        confirmed_peers.clear();
        last_agreement.reset();
        last_post.clear();
        notice = displayed = Notice::none;
        notice_window = 0;
        if (lobby) ++round;
    }

    bool content_available() {
        if (content) return true;
        if (inspection.valid() && inspection.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try { content = inspection.get(); }
            catch (const std::exception& e) { inspection_failed = true; runtime_event(e.what()); }
            catch (...) { inspection_failed = true; }
        }
        if (!content) notice = inspection_failed ? Notice::local_error : Notice::waiting;
        return content.has_value();
    }

    std::optional<std::string> property(Lobby lobby, const Entity& member, const char* key,
                                        std::size_t maximum) const {
        const char* value{};
        if (FAILED(sdk.property(lobby, &member, key, &value)) || !value) return {};
        const auto size = strnlen_s(value, maximum + 1);
        if (size > maximum) return {};
        return std::string(value, size);
    }

    void post(Lobby lobby, const EntityName& local, std::uint64_t now,
              const std::vector<std::pair<const char*, std::string>>& writes) {
        if (writes.empty()) return;
        std::string signature;
        std::vector<const char*> keys, values;
        for (const auto& [key, value] : writes) {
            append_field(signature, key);
            append_field(signature, value);
            keys.push_back(key);
            values.push_back(value.c_str());
        }
        if (now < next_post && signature == last_post) return;
        last_post = std::move(signature);
        next_post = now + 5000;
        const MemberUpdate update{static_cast<std::uint32_t>(keys.size()), keys.data(), values.data()};
        const auto entity = local.native();
        const auto hr = sdk.post(lobby, &entity, nullptr, &update, nullptr);
        if (SUCCEEDED(hr)) runtime_event("MPFINGERPRINT published round=" + std::to_string(round));
        else runtime_event("MPFINGERPRINT submit_rejected hr=" + std::to_string(static_cast<std::uint32_t>(hr)));
    }

    std::vector<std::string> native_selection(const NativeRoster& roster) const {
        std::vector<std::string> humans;
        for (const auto& [id, observer] : roster.players)
            if (!observer) humans.push_back(id);
        return humans;
    }

    void report(const exchange::ExchangeResult& result, std::size_t members) {
        const Observed state{result.status, members, result.awaiting.size(), result.mismatching.size()};
        if (state == last_result) return;
        last_result = state;
        runtime_event("MPFINGERPRINT state=" + std::string(status_name(result.status))
            + " members=" + std::to_string(members) + " awaiting=" + std::to_string(result.awaiting.size())
            + " mismatching=" + std::to_string(result.mismatching.size()) + " round=" + std::to_string(round));
    }

    exchange::Status poll(const std::uint8_t* self, const std::vector<std::string>* required = nullptr,
                          const NativeRoster* native_roster = nullptr) {
        // QlocPFMultiplayer holds the game lobby and its authenticated entity inline.
        const auto lobby = *reinterpret_cast<Lobby const*>(self + 0x46c);
        if (lobby != last_lobby) reset(lobby);
        if (!lobby) return exchange::Status::unknown;
        const auto now = GetTickCount64();
        if (!required && now < next_read) return exchange::Status::unknown;
        next_read = now + 250;

        const auto local = *reinterpret_cast<const Entity*>(self + 0x478);
        if (!local.id || !local.type) return exchange::Status::unknown;
        const EntityName local_name{local.id, local.type};
        const char* lobby_id_ptr{};
        if (FAILED(sdk.lobby_id(lobby, &lobby_id_ptr)) || !lobby_id_ptr || !*lobby_id_ptr)
            return exchange::Status::unknown;
        const std::string lobby_id(lobby_id_ptr);
        if (!last_id.empty() && last_id != lobby_id) {
            reset(lobby);
            next_read = now + 250;
        }
        last_id = lobby_id;

        const Entity* owner{};
        if (FAILED(sdk.owner(lobby, &owner))) return exchange::Status::unknown;
        if (!owner || !owner->id || !owner->type) {
            // An unowned lobby ends the old host's round even if the same host returns.
            exchange.reset();
            agreement.invalidate();
            notice = Notice::waiting;
            report({}, 0);
            return exchange::Status::unknown;
        }
        const EntityName owner_name{owner->id, owner->type};
        if (native_roster && (native_roster->owner != owner_name.id || native_roster->local != local_name.id))
            return exchange::Status::unknown;
        std::uint32_t count{};
        const Entity* members{};
        if (FAILED(sdk.members(lobby, &count, &members)) || (count && !members)) {
            report({}, 0);
            return exchange::Status::unknown;
        }
        std::vector<EntityName> names;
        names.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            if (!members[i].id || !members[i].type) {
                report({}, count);
                return exchange::Status::unknown;
            }
            names.push_back({members[i].id, members[i].type});
        }

        if (!content_available()) return exchange::Status::pending;
        std::string effective = content->installed;
        append_field(effective, content->supplement);
        append_field(effective, effective_package_order(rise, game, content->packages, additive_enabled));
        exchange::View view{lobby_id, owner_name.key(), local_name.key(), setup_selection(rise), hash_text(effective), {}};
        std::set<std::string> connected;
        std::map<std::string, std::string> installations;
        std::vector<agreement::Vote> votes;
        std::optional<std::string> proposal;
        std::set<std::string> missing;
        bool missing_established = false;
        bool installation_difference = false;
        for (const auto& member : names) {
            const auto native = member.native();
            auto& current = view.members.emplace_back(exchange::Member{member.key(), {}});
            std::uint32_t connection{};
            if (FAILED(sdk.member_status(lobby, &native, &connection)) || connection != 1) continue;
            connected.insert(current.id);
            current.property = property(lobby, native, exchange::property_key, 99);
            votes.push_back({current.id, property(lobby, native, agreement::vote_key, 99)});
            if (current.id == view.owner) proposal = property(lobby, native, agreement::proposal_key, 101);
            const auto installation = property(lobby, native, exchange::installation_key, 64);
            if (installation && installation->size() == 64 && std::ranges::all_of(*installation, [](char c) {
                    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
                })) {
                installations.emplace(current.id, *installation);
                confirmed_peers.insert(current.id);
                installation_difference |= current.id != view.local && *installation != content->installed;
            } else if (current.id != view.local) {
                missing.insert(current.id);
                const auto entry = unconfirmed.try_emplace(current.id, now).first;
                missing_established |= now - entry->second >= 5000;
            }
        }
        std::erase_if(unconfirmed, [&](const auto& value) { return !missing.contains(value.first); });
        std::erase_if(confirmed_peers, [&](const auto& id) {
            return !std::ranges::contains(view.members, id, &exchange::Member::id);
        });
        for (const auto& id_key : connected) view.scope += id_key + '\n';
        const auto result = exchange.poll(view, fresh_challenge);
        report(result, names.size());
        auto current_roster = required ? NativeRoster{} : network_roster(rise, net);
        auto current_humans = native_selection(current_roster);
        const auto& humans = required ? *required : current_humans;
        const bool owner_and_local_match = required ||
            (current_roster.owner == owner_name.id && current_roster.local == local_name.id);
        std::vector<std::string> canonical;
        if (owner_and_local_match) for (const auto& id : humans) {
            const auto member = std::ranges::find(names, id, &EntityName::id);
            if (member == names.end() || std::ranges::find(member + 1, names.end(), id, &EntityName::id) != names.end()) {
                canonical.clear();
                break;
            }
            canonical.push_back(member->key());
        }
        if (!canonical.empty() && !std::ranges::contains(canonical, view.owner)) canonical.push_back(view.owner);
        auto decision = exchange::Status::unknown;
        agreement::Result agreed;
        const auto local_installation = installations.find(view.local);
        const bool local_confirmed = local_installation != installations.end() &&
            local_installation->second == content->installed;
        const auto confirmed_mismatch = [&](const auto& id) {
            return installations.contains(id) && std::ranges::contains(result.mismatching, id);
        };
        if (!canonical.empty()) {
            const auto known_difference = std::ranges::any_of(canonical, [&](const auto& id) {
                const auto value = installations.find(id);
                return id != view.local && value != installations.end() && value->second != content->installed;
            });
            const auto has_unconfirmed_peer = std::ranges::any_of(canonical, [&](const auto& id) {
                return id != view.local && !confirmed_peers.contains(id);
            });
            const auto all_present = std::ranges::all_of(canonical, [&](const auto& id) {
                return installations.contains(id);
            });
            agreed = agreement.poll(view, result, canonical, proposal, votes, local_confirmed && all_present && !known_difference,
                                    fresh_challenge);
            decision = exchange::compatibility_status(local_confirmed && all_present ? agreed.status : exchange::Status::pending,
                known_difference || std::ranges::any_of(canonical, confirmed_mismatch), has_unconfirmed_peer);
        } else {
            // Withdraw any previously published proposal when the native roster cannot be established.
            agreed = agreement.poll(view, result, canonical, proposal, votes, false, fresh_challenge);
        }
        if (!required && last_agreement != decision) {
            last_agreement = decision;
            runtime_event("MPFINGERPRINT agreement=" + std::string(status_name(decision)));
        }
        if (installation_difference) notice = Notice::install_mismatch;
        else if (std::ranges::any_of(result.mismatching, confirmed_mismatch)) notice = Notice::session_mismatch;
        else if (missing_established) notice = Notice::missing;
        else if (decision == exchange::Status::matched && missing.empty()) notice = Notice::matched;
        else notice = Notice::waiting;

        if (!required && connected.contains(view.local)) {
            std::vector<std::pair<const char*, std::string>> writes;
            if (!local_confirmed)
                writes.emplace_back(exchange::installation_key, content->installed);
            if (result.desired_property) writes.emplace_back(exchange::property_key, *result.desired_property);
            if (agreed.propose) writes.emplace_back(agreement::proposal_key, *agreed.propose);
            if (agreed.vote) writes.emplace_back(agreement::vote_key, *agreed.vote);
            post(lobby, local_name, now, writes);
        }
        return decision;
    }

    std::uint32_t game_lobby_service() const {
        const auto service = proxy + 0xc3a88;
        if (read<std::uint32_t>(service) != proxy + 0x9adc4) return 0;
        const auto qloc = service + 0x2c8;
        return read<std::uint32_t>(qloc + 0x46c) ? qloc : 0;
    }

    exchange::Status check_participants(std::uint32_t qloc, bool require_full = false) {
        if (thread.load(std::memory_order_relaxed) != GetCurrentThreadId() || busy) return exchange::Status::unknown;
        const auto roster = network_roster(rise, net, require_full);
        if (roster.players.empty()) return exchange::Status::unknown;
        std::vector<std::string> humans;
        for (const auto& [id, observer] : roster.players)
            if (!observer) humans.push_back(id);
        const Polling polling(busy);
        return poll(reinterpret_cast<const std::uint8_t*>(qloc), &humans, &roster);
    }

    exchange::StartDecision automatic_decision(AutomaticPath path, std::uint32_t qloc) {
        const auto lobby = read<Lobby>(qloc + 0x46c);
        if (last_lobby != lobby) reset(lobby);
        const auto now = GetTickCount64();
        auto& attempt = automatic[static_cast<std::size_t>(path)];
        if (now >= attempt.next_read) {
            attempt.status = check_participants(qloc, path == AutomaticPath::quickmatch);
            attempt.next_read = now + 250;
        }
        const auto decision = attempt.window.check(attempt.status, now, 15000);
        if (attempt.last_decision != decision) {
            attempt.last_decision = decision;
            const auto route = path == AutomaticPath::quickmatch ? "quickmatch" :
                path == AutomaticPath::legacy ? "legacy_quickmatch" : "countdown";
            runtime_event("MPFINGERPRINT automatic=" + std::string(route) +
                " state=" + std::string(status_name(attempt.status)));
        }
        return decision;
    }
};

namespace {
void after_dispatch(safetyhook::Context& context) noexcept {
    NativeEnvironment environment;
    if (!active || !context.esi) return;
    const auto caller = GetCurrentThreadId();
    DWORD unset{};
    active->thread.compare_exchange_strong(unset, caller, std::memory_order_relaxed);
    if (active->thread.load(std::memory_order_relaxed) != caller || active->busy) return;
    const Polling polling(active->busy);
    try { active->poll(reinterpret_cast<const std::uint8_t*>(context.esi)); }
    catch (...) {
        active->exchange.reset();
        active->notice = Notice::local_error;
        const State::Observed unknown{exchange::Status::unknown, 0, 0, 0};
        if (active->last_result != unknown) runtime_event("MPFINGERPRINT state=unknown reason=local_error");
        active->last_result = unknown;
    }
}

void before_manual_start(safetyhook::Context& context) noexcept {
    NativeEnvironment environment;
    if (!active || static_cast<std::int32_t>(context.esi) <= 0) return;
    auto& state = *active;
    auto status = exchange::Status::unknown;
    try {
        if (!context.edi || context.edi != read<std::uint32_t>(state.rise + 0x8ab3a0) ||
            (read<std::uint32_t>(context.edi + 0x1f24) & 2u)) return;
        if (state.thread.load(std::memory_order_relaxed) == GetCurrentThreadId() && !state.busy && state.net) {
            const auto service = state.proxy + 0xc3a88;
            if (read<std::uint32_t>(service) == state.proxy + 0x9adc4) {
                const auto humans = native_humans(state.rise, state.net);
                if (!humans.empty()) {
                    // This call reads one fresh SDK view. Any publication remains on the
                    // dispatch hook so retries cannot queue requests from the Start handler.
                    const Polling polling(state.busy);
                    status = state.poll(reinterpret_cast<const std::uint8_t*>(service + 0x2c8), &humans);
                }
            }
        }
    } catch (...) {}

    switch (status) {
        case exchange::Status::pending:
            context.esi = 0;
            runtime_event("MPFINGERPRINT prestart=held state=pending");
            break;
        case exchange::Status::mismatch:
            context.esi = 0;
            runtime_event("MPFINGERPRINT prestart=held state=mismatch");
            break;
        case exchange::Status::matched:
            runtime_event("MPFINGERPRINT prestart=matched");
            break;
        case exchange::Status::advisory:
            runtime_event("MPFINGERPRINT prestart=unconfirmed_peers");
            break;
        default:
            runtime_event("MPFINGERPRINT prestart=unverified");
            break;
    }
}
bool current_setup(const State& state, std::uint32_t setup) {
    return setup && setup == read<std::uint32_t>(state.rise + 0x8ab3a0) &&
        !(read<std::uint32_t>(setup + 0x1f24) & 2u);
}

bool callback_thread(const State& state) noexcept {
    return state.net && state.thread.load(std::memory_order_relaxed) == GetCurrentThreadId() && !state.busy;
}

void quickmatch_ready(safetyhook::Context& context) noexcept {
    NativeEnvironment environment;
    try {
        if (!active || !callback_thread(*active) || !context.esi ||
            read<std::uint32_t>(context.esi + 0x6370) != 8) return;
        const auto service = active->game_lobby_service();
        if (!service) return;
        const auto decision = active->automatic_decision(AutomaticPath::quickmatch, service);
        if (decision == exchange::StartDecision::proceed) return;
        // Ready is retried by GameSpy. Rejection uses its existing leave and re-search path.
        context.eip = active->rise + 0x55e1e5;
        if (decision == exchange::StartDecision::reject) {
            const auto system = read<std::uint32_t>(active->rise + 0xa335c8);
            if (system && read<std::uint32_t>(system) == active->net + 0x7637c) {
                context.eip = active->rise + 0x55df4f;
                runtime_event("MPFINGERPRINT quickmatch=restart_search");
            }
        }
    } catch (...) { runtime_event("MPFINGERPRINT quickmatch=unverified"); }
}

void legacy_ready(safetyhook::Context& context) noexcept {
    NativeEnvironment environment;
    try {
        if (!context.eax || !active || !callback_thread(*active) || !current_setup(*active, context.esi)) return;
        const auto service = active->game_lobby_service();
        if (service && active->automatic_decision(AutomaticPath::legacy, service) == exchange::StartDecision::wait)
            context.eax = 0;
        // The common entry handles rejection and cleanup for guests without a UI timeout.
    } catch (...) {}
}

void retry_legacy(safetyhook::Context& context) noexcept {
    NativeEnvironment environment;
    try {
        if (!active || !callback_thread(*active) || !current_setup(*active, context.esi)) return;
        if (active->game_lobby_service()) {
            if (context.esi != active->notice_window) {
                active->notice_window = context.esi;
                active->displayed = Notice::none;
            }
            if (active->notice != active->displayed) {
                const auto text = notice_text(active->notice);
                if (!text.empty()) lobby_notice(active->rise, text);
                active->displayed = active->notice;
            }
        }
        const auto& attempt = active->automatic[static_cast<std::size_t>(AutomaticPath::legacy)];
        if (attempt.last_decision != exchange::StartDecision::wait || GetTickCount64() < attempt.next_read ||
            read<std::uint32_t>(context.esi + 0x1f44)) return;
        if (!active->game_lobby_service()) return;
        context.ecx = 1;
        context.eip = active->rise + 0x1bbd4e; // Resume at the native dirty-flag TEST.
    } catch (...) {}
}

void legacy_quickmatch_dispatch(safetyhook::Context& context) noexcept {
    NativeEnvironment environment;
    try {
        if (!active || !context.esi || context.ecx != context.esi || !callback_thread(*active)) return;
        const auto service = active->game_lobby_service();
        if (service && active->automatic_decision(AutomaticPath::legacy, service) == exchange::StartDecision::wait)
            context.eip = active->rise + 0x5767c3;
    } catch (...) {}
}

void countdown_ready(safetyhook::Context& context) noexcept {
    NativeEnvironment environment;
    try {
        if (!active || !callback_thread(*active) || !context.ecx || !current_setup(*active, context.esi) ||
            context.ecx != read<std::uint32_t>(active->rise + 0x80622c)) return;
        const auto ready = context.eax & 0xffu;
        if (ready != 11) {
            if (ready < 11) active->automatic[static_cast<std::size_t>(AutomaticPath::countdown)] = {};
            return;
        }
        const auto service = active->game_lobby_service();
        if (!service) return;
        const auto system = read<std::uint32_t>(active->rise + 0xa335c8);
        if (!system || read<std::uint32_t>(system) != active->net + 0x7637c ||
            !(read<std::uint32_t>(system + 0x58) & 1u)) return;
        const auto decision = active->automatic_decision(AutomaticPath::countdown, service);
        if (decision == exchange::StartDecision::proceed) return;
        const auto timer = context.esi + 0x25a4;
        if (decision == exchange::StartDecision::wait &&
            read<std::uint32_t>(timer) == context.esi && (read<std::uint32_t>(timer + 4) & 1u) &&
            read<std::uint32_t>(timer + 0x18) == 0) {
            using Pulse = int (__thiscall*)(void*);
            const auto pulse = reinterpret_cast<Pulse>(active->rise + 0x138250);
            if (pulse(reinterpret_cast<void*>(timer)) == 0) {
                context.eip = active->rise + 0x1c32b8;
                return;
            }
        }
        // The native send sequence publishes the same Ready=1 used by
        // SetupWin's ordinary all-peer countdown cancellation.
        *reinterpret_cast<std::uint8_t*>(context.ecx + 0x3a) = 1;
        context.eip = active->rise + 0x1c322a;
        runtime_event("MPFINGERPRINT countdown=cancel");
    } catch (...) {}
}

void before_network_game(safetyhook::Context& context) noexcept {
    NativeEnvironment environment;
    if (!active || !active->net) return;
    bool managed = false;
    try {
        if (!context.esi || context.ecx != context.esi ||
            context.esi != read<std::uint32_t>(active->rise + 0x8061ec)) return;
        const auto system = read<std::uint32_t>(active->rise + 0xa335c8);
        if (!system || read<std::uint32_t>(system) != active->net + 0x7637c) return;
        const auto service = active->game_lobby_service();
        if (!service) return;
        managed = true;
        const auto status = active->check_participants(service);
        if (status == exchange::Status::matched || status == exchange::Status::advisory) {
            runtime_event(status == exchange::Status::matched ? "MPFINGERPRINT network_entry=matched"
                : "MPFINGERPRINT network_entry=unconfirmed_peers");
            return;
        }
        runtime_event("MPFINGERPRINT network_entry=rejected state=" + std::string(status_name(status)));
    } catch (...) {}
    // Omit the void Game::run call only. Its caller handles native cleanup.
    if (managed) context.eip = active->rise + 0x187688;
}
}

Binding::Binding() = default;
Binding::~Binding() {
    if (active == state_.get()) active = nullptr;
}

std::vector<HookRequest> Binding::prepare(HMODULE proxy, HMODULE sdk, const RoNFixesPluginHostV1& host) {
    if (active || !sdk) throw std::runtime_error("PlayFab fingerprint transport unavailable");
    const auto identity = inspect_binary(module_path(sdk));
    if (identity.sha256 != "3a6e7a0fadce8c9ddb5da8a571de4c58fb9f040faf6a5f68c9962d93e4c4fad8" ||
        identity.guid != "adb1a626-007f-4f2f-9970-b98f736401d8" || identity.age != 1 ||
        identity.machine != IMAGE_FILE_MACHINE_I386)
        throw std::runtime_error("Unsupported PlayFab identity for fingerprint exchange");

    auto snapshot_path = fs::path(host.profile);
    snapshot_path.replace_extension(L".ronmods");
    auto state = std::make_unique<State>();
    state->game = fs::path(host.game_exe).parent_path();
    state->additive_enabled = host.feature_enabled && host.feature_enabled(host.context, "additive_mods");
    std::vector<NativePlugin> natives;
    RoNFixesNetworkedPluginV1 entry{};
    if (host.networked_plugin) {
        for (std::uint32_t index = 0; host.networked_plugin(host.context, index, &entry); ++index)
            natives.push_back({entry.id, entry.version, entry.path, entry.configuration ? entry.configuration : ""});
    }
    state->inspection = std::async(std::launch::async, load_content, state->game, snapshot_path, std::move(natives));
    state->rise = reinterpret_cast<std::uint32_t>(GetModuleHandleW(nullptr));
    state->proxy = reinterpret_cast<std::uint32_t>(proxy);
    if (const auto net = GetModuleHandleW(L"CrossplayNetLib.dll"); net &&
        is_ee2024_net(inspect_binary(module_path(net))))
        state->net = reinterpret_cast<std::uint32_t>(net);
    state->sdk.lobby_id = procedure<decltype(Sdk::lobby_id)>(sdk, "PFLobbyGetLobbyId", 0x13e00);
    state->sdk.owner = procedure<decltype(Sdk::owner)>(sdk, "PFLobbyGetOwner", 0x14f10);
    state->sdk.members = procedure<decltype(Sdk::members)>(sdk, "PFLobbyGetMembers", 0x14b50);
    state->sdk.member_status = procedure<decltype(Sdk::member_status)>(sdk, "PFLobbyGetMemberConnectionStatus", 0x14540);
    state->sdk.property = procedure<decltype(Sdk::property)>(sdk, "PFLobbyGetMemberProperty", 0x14740);
    state->sdk.post = procedure<decltype(Sdk::post)>(sdk, "PFLobbyPostUpdate", 0x15870);
    state_ = std::move(state);
    active = state_.get();
    return {{"fingerprint_after_lobby_dispatch", 0x31e9c, {0x8b, 0xce, 0xe8, 0xed, 0x40, 0x00, 0x00},
             HookKind::mid_hook, reinterpret_cast<void*>(after_dispatch)}};
}

std::vector<HookRequest> Binding::start_hooks() const {
    // The displaced TEST/JLE consumes ESI before any lobby lock or button disable.
    return {{"fingerprint_check_before_manual_start", 0x1c5df8, {0x85, 0xf6, 0x0f, 0x8e, 0x1c, 0x01, 0, 0},
             HookKind::mid_hook, reinterpret_cast<void*>(before_manual_start)},
            {"fingerprint_quickmatch_ready", 0x55e1ad, {0x8b, 0x86, 0xbc, 0x63, 0, 0},
             HookKind::mid_hook, reinterpret_cast<void*>(quickmatch_ready)},
            {"fingerprint_legacy_quickmatch_dispatch", 0x5767be, {0xe8, 0xad, 0xd5, 0xff, 0xff},
             HookKind::mid_hook, reinterpret_cast<void*>(legacy_quickmatch_dispatch)},
            {"fingerprint_legacy_ready", 0x1b6e66, {0x85, 0xc0, 0x0f, 0x84, 0xd5, 0x02, 0, 0},
             HookKind::mid_hook, reinterpret_cast<void*>(legacy_ready)},
            {"fingerprint_legacy_retry", 0x1bbd48, {0x8b, 0x8e, 0x44, 0x1f, 0, 0},
             HookKind::mid_hook, reinterpret_cast<void*>(retry_legacy)},
            {"fingerprint_countdown_ready", 0x1c321d, {0xfe, 0xc0, 0x88, 0x41, 0x3a},
             HookKind::mid_hook, reinterpret_cast<void*>(countdown_ready)},
            {"fingerprint_network_entry", 0x187683, {0xe8, 0x08, 0xcf, 0xff, 0xff},
             HookKind::mid_hook, reinterpret_cast<void*>(before_network_game)}};
}
}
