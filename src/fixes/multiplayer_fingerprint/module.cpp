#include <RoNFixes/feature_status.h>
#ifdef RONMODBASE_LOAD_PROBE
#include "load_probe.hpp"
#include "transport_wire.hpp"
#include <cstring>
#include <intrin.h>
#endif
#include "module.hpp"
#include "native_lobby.hpp"
#include "core/platform.hpp"
#include "core/lobby_share.hpp"
#include "mods/lobby_profile_packet.hpp"
#include "game/ee2024/command_outbox.hpp"
#include "game/ee2024/bhs_lobby_transport.hpp"
#include "mods/bhs_lobby_transfer.hpp"
#include "game/ee2024/native_strings.hpp"
#include "mods/game_language.hpp"
#include "mods/lobby_fingerprint.hpp"
#include "mods/virtual_lobby.hpp"
#include "mods/lobby_mod_diagnostics.hpp"
#include "mods/lobby_start_agreement.hpp"
#include "mods/installed_packages.hpp"
#include <bcrypt.h>
#include <intrin.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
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
namespace diagnostics = mods::lobby_mod_diagnostics;
namespace profiles = mods::lobby_profile_packet;
namespace bhs_transfer = mods::bhs_lobby_transfer;
namespace bhs_native = ee2024::bhs_lobby_transport;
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
    HRESULT (__stdcall *property_keys)(Lobby, const Entity*, std::uint32_t*, const char* const**);
    HRESULT (__stdcall *post)(Lobby, const Entity*, const void*, const MemberUpdate*, void*);
};

#ifdef RONMODBASE_LOAD_PROBE
#include "transport_completion.hpp"
#endif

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
        case exchange::Status::unconfirmed: return "unconfirmed";
        case exchange::Status::incompatible: return "incompatible";
        case exchange::Status::local_error: return "local_error";
        default: return "unknown";
    }
}

enum class Notice { none, virtual_xml, waiting, missing, incompatible, install_mismatch, session_mismatch, local_error, timeout, matched };

bool german_messages() noexcept {
    return game_language::active_or_english() == "de";
}

std::wstring_view notice_text(Notice notice) {
    const bool german = german_messages();
    switch (notice) {
    case Notice::virtual_xml:
        return german ? L"RONModBase: Start gesperrt. Virtuelle XML nur im Solo-Spiel. Configured-Export verwenden."
                      : L"RONModBase: Start blocked. Virtual XML is Solo only. Use Configured export.";
    case Notice::install_mismatch:
        return german ? L"RONModBase: Start gesperrt. Installierte Pflichtmods oder Einstellungen weichen ab."
                      : L"RONModBase: Start blocked. Installed required mods or settings differ.";
    case Notice::session_mismatch:
        return german ? L"RONModBase: Start gesperrt. Aktive Mods, Ladereihenfolge oder Zusatzdaten weichen ab."
                      : L"RONModBase: Start blocked. Active mods, load order or additional data differ.";
    case Notice::missing:
        return german ? L"RONModBase: Start gesperrt. Ein Spieler hat seine Mods noch nicht bestätigt."
                      : L"RONModBase: Start blocked. A player has not confirmed their mods.";
    case Notice::incompatible:
        return german ? L"RONModBase: Start gesperrt. Alle Spieler benötigen eine kompatible RONModBase-Version."
                      : L"RONModBase: Start blocked. All participants need a compatible RONModBase version.";
    case Notice::local_error:
        return german ? L"RONModBase: Start gesperrt. Lokale Mods konnten nicht geprüft werden."
                      : L"RONModBase: Start blocked. Local mods could not be checked.";
    case Notice::timeout:
        return german ? L"RONModBase: Start gesperrt. Die Lobby-Prüfung hat keine vollständige Bestätigung erhalten."
                      : L"RONModBase: Start blocked. The lobby check did not receive a complete confirmation.";
    case Notice::waiting:
        return german ? L"RONModBase prüft die Multiplayer-Mods." : L"RONModBase is checking multiplayer mods.";
    case Notice::matched:
        return german ? L"RONModBase hat die Multiplayer-Mods für diese Partie bestätigt."
                      : L"RONModBase confirmed multiplayer mods for this match.";
    default: return {};
    }
}
struct LocalContent {
    mods::GameplayInventory gameplay;
    std::vector<diagnostics::Entry> details;
    std::map<std::string, std::wstring, std::less<>> names;
};

struct ActiveContent {
    mod_settings::VirtualLobbyPlan xml;
    std::string digest;
    std::vector<mods::PackageFingerprintItem> details;
};

std::string hash_text(std::string_view text) {
    return sha256(std::span(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
}

void append_field(std::string& text, std::string_view value) {
    text += std::to_string(value.size());
    text.push_back(':');
    text.append(value);
}

LocalContent load_content(const fs::path& game, const fs::path& profile, std::vector<mods::NativeGameplayPlugin> natives,
    std::string executable_sha256) {
    LocalContent content;
    mods::GameplayInventoryDetails details;
    content.gameplay = mods::inspect_gameplay_inventory(game, profile, mods::steam_workshop_roots(game), natives, &details, executable_sha256);
    content.details.push_back({"engine:large_address_aware", hash_text(
        executable_sha256 == ee2024_laa_hash ? "large_address_aware" : "stock")});
    runtime_event("MPFINGERPRINT engine=" + std::string(executable_sha256 == ee2024_laa_hash ? "large_address_aware" : "stock") +
        " SHA256=" + executable_sha256);
    for (auto& plugin : details.natives) {
        content.details.push_back({"plugin:" + plugin.id, std::move(plugin.contract_sha256)});
        runtime_event("MPFINGERPRINT local DLL " + plugin.id + " " + plugin.version + " SHA256=" + plugin.file_sha256);
    }
    for (auto& item : mods::installed_package_fingerprints(details.declared))
        content.details.push_back({"declared:" + item.id, std::move(item.digest)});
    for (const auto& package : details.declared.packages) {
        if (package.metadata.network_mode == additive_mods::NetworkMode::networked) {
            content.names.emplace(package.metadata.id, package.metadata.name);
            runtime_event("MPFINGERPRINT local package " + package.metadata.id + " SHA256=" + package.payload_sha256);
        }
    }
    return content;
}

// Separate advisory properties from the start agreement. They retain their
// own bounded state and can fail without delaying any admission message.
constexpr std::array detail_keys{"ronfixes_detail_0", "ronfixes_detail_1", "ronfixes_detail_2", "ronfixes_detail_3"};
static_assert(detail_keys.size() == diagnostics::max_chunks);

std::string details_binding(std::string_view installation, std::string_view session_record) {
    std::string key;
    append_field(key, installation);
    append_field(key, session_record);
    return hash_text(key);
}

std::string_view change_code(diagnostics::Change change) {
    switch (change) {
    case diagnostics::Change::missing_locally: return "missing_locally";
    case diagnostics::Change::missing_remotely: return "missing_on_peer";
    case diagnostics::Change::different: return "contract_differs";
    case diagnostics::Change::order: return "load_order_differs";
    }
    return {};
}

std::wstring chat_text(std::wstring text, std::size_t limit = 76) {
    for (auto& ch : text)
        if (ch < 32 || (ch >= 127 && ch < 160)) ch = L' ';
    if (text.size() > limit) {
        text.resize(limit - 1);
        if (!text.empty() && text.back() >= 0xd800 && text.back() <= 0xdbff) text.pop_back();
        text += L'…';
    }
    return text;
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

struct SetupSelection {
    std::uint64_t game_mod{};
    std::uint64_t scenario_mod{};
    std::string scope;
};

SetupSelection setup_selection(std::uint32_t rise) {
    const auto connection = read<std::uint32_t>(rise + 0x80622c);
    if (!connection) return {};
    const auto mod = read<std::uint64_t>(connection + 0xa3e);
    const auto scenario = read<std::uint64_t>(connection + 0xa7f);
    const auto scenario_or_script = read<std::array<char, 180>>(connection + 0x2c6);
    const auto save = read<std::array<wchar_t, 260>>(connection + 0x37a);
    std::string selection(reinterpret_cast<const char*>(&mod), sizeof(mod));
    selection.append(reinterpret_cast<const char*>(&scenario), sizeof(scenario));
    selection += utf8(std::wstring_view(save.data(), wcsnlen_s(save.data(), save.size())));
    selection.push_back('\0');
    selection.append(scenario_or_script.data(), strnlen_s(scenario_or_script.data(), scenario_or_script.size()));
    return {mod, scenario, std::move(selection)};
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
    std::uint32_t owner_player{};
    bool local_owner{};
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
    if (!roster.players.at(roster.owner)) roster.owner_player = owner;
    roster.local_owner = !roster.players.at(roster.owner) && local == owner;
    return roster;
}

std::vector<std::string> native_humans(std::uint32_t rise, NativeRoster roster) {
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

std::int32_t confirmed_host_seat(std::uint32_t rise, const NativeRoster& roster) noexcept {
    const auto connection = read<std::uint32_t>(rise + 0x80622c);
    if (!connection || !roster.owner_player) return -1;

    // SetupWin copies each server player ID into the same indexed GameInfo slot.
    // Freeze the admitted ID's seat before Game::run can dispatch migrations or drops.
    std::int32_t match = -1;
    try {
        for (std::int32_t seat = 0; seat < 8; ++seat) {
            const auto row = connection + static_cast<std::uint32_t>(seat) * 0x3b;
            if (read<std::uint8_t>(row + 0x34) || player_id(row) != roster.owner) continue;
            if (match >= 0) return -1;
            match = seat;
        }
    } catch (...) { return -1; }
    return match;
}
enum class AutomaticPath { quickmatch, legacy, countdown };
struct AutomaticAttempt {
    exchange::StartWindow window;
    exchange::Status status{exchange::Status::unknown};
    std::uint64_t next_read{};
    std::optional<exchange::StartDecision> last_decision;
    std::uint64_t notice_until{};
    bool notice_named{};
};
}

struct MatchedStart {
    std::string simulation;
    std::string manifest;
    std::string bhs;
    std::uint32_t owner_player{};
    std::int32_t owner_seat{-1};
    bool local_owner{};
};

struct BoundHost {
    std::uintptr_t game{};
    std::uint32_t player{};
    HostAuthorityGrant grant;
};

struct State {
    Sdk sdk{};
    fs::path game;
    std::wstring log_path;
    std::future<LocalContent> inspection;
    std::optional<LocalContent> content;
    bool inspection_failed{};
    std::vector<mod_settings::VirtualRules> virtual_packages;
    std::future<ActiveContent> active_package_inspection;
    PackageProjection active_packages;
    std::optional<ActiveContent> active_package_content;
    std::uint64_t active_package_round{};
    std::string active_package_language;
    std::string package_projection_error;
    std::string inspection_error, package_inspection_error;
    bool additive_enabled{};
    std::uint32_t rise{}, proxy{}, net{};
    exchange::Exchange exchange;
    agreement::Agreement agreement;
    ReadReplayOffer read_replay_offer{};
    ReadBhsLobbyOffer read_bhs{};
    ConsumeBhsLobbyOffer consume_bhs{};
    ReadHostBhsBundle read_host_bhs{};
    ConsumeWireBhsBundle consume_wire_bhs{};
    bhs_native::Binding bhs_transport;
    bool bhs_transport_ready{};
    struct BhsPeer {
        std::uintptr_t player{};
        std::string ready;
        std::uint32_t sent{};
        std::uint32_t attempt{};
    };
    struct BhsRound {
        std::string lobby, owner, local, scope, announced;
        std::uint64_t bhs_progress{};
        std::uint32_t attempt{};
        std::map<std::string, BhsPeer, std::less<>> peers;
        std::optional<bhs_transfer::Offer> offer;
        std::vector<std::uint8_t> bytes;
        bhs_transfer::Receiver receiver;
    } bhs_round;
    std::uint32_t next_bhs_revision{};
    agreement::ReplayStartPermit replay_start;
    agreement::ReplaySimulationScope replay_simulation;
    BoundHost host;
    Lobby last_lobby{};
    std::string last_id;
    std::uint64_t round{}, next_read{};
    exchange::UpdatePacer pacer;
    std::vector<std::pair<const char*, std::optional<std::string>>> last_writes;
    std::atomic<DWORD> thread{};
    bool busy{};
    using Observed = std::tuple<exchange::Status, std::size_t, std::size_t, std::size_t>;
    std::optional<Observed> last_result;
    std::array<AutomaticAttempt, 3> automatic;
    std::map<std::string, std::uint64_t> unconfirmed;
    std::optional<exchange::Status> last_agreement;
    Notice notice{}, displayed{};
    std::uint32_t notice_window{};
    std::uint64_t next_details_post{}, next_details_cleanup{};
    std::uint64_t timeout_notice_until{};
    std::string visible_details_binding, conflict_scope;
    std::vector<std::wstring> detail_lines, displayed_lines;
    bool named_conflicts{};
    std::vector<std::string> logged_conflicts;
    sharing::Channel channel;
    std::uint64_t setup_until{}, next_offer{};
    std::string offer_signature;

    void reset(Lobby lobby) noexcept {
        bhs_round = {};
        channel.clear();
        next_offer = setup_until = 0;
        offer_signature.clear();
        last_lobby = lobby;
        last_id.clear();
        exchange.reset();
        agreement.reset();
        replay_start.reset();
        last_result.reset();
        next_read = 0;
        pacer.reset();
        last_writes.clear();
        automatic = {};
        unconfirmed.clear();
        last_agreement.reset();
        notice = displayed = Notice::none;
        notice_window = 0;
        next_details_post = next_details_cleanup = timeout_notice_until = 0;
        visible_details_binding.clear();
        conflict_scope.clear();
        detail_lines.clear();
        displayed_lines.clear();
        named_conflicts = false;
        logged_conflicts.clear();
        if (lobby) ++round;
    }

    bool content_available() {
        if (content) return true;
        if (inspection.valid() && inspection.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try { content = inspection.get(); }
            catch (const std::exception& e) { inspection_failed = true; inspection_error = e.what(); runtime_event(e.what()); }
            catch (...) { inspection_failed = true; }
        }
        if (!content) notice = inspection_failed ? Notice::local_error : Notice::waiting;
        return content.has_value();
    }

    bool active_packages_available(PackageProjection projection) {
        if (active_package_inspection.valid()) {
            if (active_package_inspection.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
                notice = Notice::waiting;
                return false;
            }
            try {
                active_package_content = active_package_inspection.get();
                if (active_package_content->xml.blocked())
                    runtime_event("MPFINGERPRINT virtual_xml=v1 start=blocked plan=" + active_package_content->xml.digest);
            }
            catch (const std::exception& e) { package_inspection_error = e.what(); runtime_event(e.what()); }
            catch (...) { runtime_event("MPFINGERPRINT active package inspection failed"); }
        }
        const auto language = game_language::active_or_english();
        if (active_package_round != round || active_packages != projection || active_package_language != language) {
            active_package_round = round;
            active_package_language = language;
            active_packages = std::move(projection);
            active_package_content.reset();
            package_inspection_error.clear();
            const auto host_module = GetModuleHandleW(L"RONModBase.dll");
            const auto query = host_module ? reinterpret_cast<RoNFixesQueryFeatureV1Fn>(
                GetProcAddress(host_module, RONFIXES_QUERY_FEATURE_V1_EXPORT)) : nullptr;
            constexpr std::string_view feature = "xml_patches";
            const bool available = query && query(feature.data(), static_cast<std::uint32_t>(feature.size())) == RF_FEATURE_ACTIVE;
            active_package_inspection = std::async(std::launch::async,
                [snapshot = virtual_packages](std::vector<mods::ActivePackage> packages, mods::ActiveXmlLoader loader) {
                    ActiveContent result;
                    result.xml = mod_settings::plan_virtual_lobby(snapshot,packages,loader.language);
                    result.digest = mods::active_packages_fingerprint(packages, &result.details, &loader);
                    return result;
                }, active_packages.active, mods::ActiveXmlLoader{game, active_package_language, available, content->gameplay.native_features, true, additive_enabled});
        }
        if (!active_package_content) notice = active_package_inspection.valid() ? Notice::waiting : Notice::local_error;
        return active_package_content.has_value();
    }

    exchange::Status check_active_packages(const SetupSelection& selection) {
        try {
            auto projection = project_packages(rise, game, content->gameplay.packages, selection.game_mod,
                                               selection.scenario_mod, additive_enabled);
            package_projection_error.clear();
            if (active_packages_available(std::move(projection))) return exchange::Status::matched;
        } catch (const std::exception& error) {
            if (package_projection_error != error.what()) {
                package_projection_error = error.what();
                runtime_event("MPFINGERPRINT active packages: " + package_projection_error);
            }
            notice = Notice::local_error;
        }
        agreement.invalidate();
        return notice == Notice::local_error ? exchange::Status::local_error : exchange::Status::pending;
    }

    std::optional<std::string> property(Lobby lobby, const Entity& member, const char* key,
                                        std::size_t maximum) const {
        const char* value{};
        if (FAILED(sdk.property(lobby, &member, key, &value)) || !value) return {};
        const auto size = strnlen_s(value, maximum + 1);
        if (size > maximum) return {};
        return std::string(value, size);
    }

    using Writes = std::vector<std::pair<const char*, std::optional<std::string>>>;

#ifdef RONMODBASE_LOAD_PROBE
#include "transport_state.hpp"
#endif

    static constexpr char bhs_key[] = "rmb_bhs_transfer_v1";

    void advertise_bhs(Lobby lobby, const EntityName& local, std::uint64_t now,
                       std::string value, bool read_only) {
        if (read_only) return;
        const auto actual = property(lobby, local.native(), bhs_key, 256);
        if (!actual || *actual != value) post(lobby, local, now, {{bhs_key, std::move(value)}});
    }

    static std::string encode_bhs_offer(const bhs_transfer::Offer& offer) {
        constexpr std::string_view hex = "0123456789abcdef";
        std::string result;
        for (auto byte : bhs_transfer::encode_offer(offer)) {
            result += hex[byte >> 4];
            result += hex[byte & 15];
        }
        return result;
    }

    static std::optional<bhs_transfer::Offer> decode_bhs_offer(std::string_view text) {
        constexpr std::string_view hex = "0123456789abcdef";
        if (text.size() % 2) return {};
        std::vector<std::uint8_t> bytes;
        for (std::size_t i = 0; i < text.size(); i += 2) {
            const auto upper = hex.find(text[i]), lower = hex.find(text[i + 1]);
            if (upper == hex.npos || lower == hex.npos) return {};
            bytes.push_back(static_cast<std::uint8_t>((upper << 4) | lower));
        }
        return bhs_transfer::decode_offer(bytes);
    }

    static bhs_transfer::Offer bhs_attempt(bhs_transfer::Offer offer, std::uint32_t attempt) noexcept {
        // A retransmit uses a separate wire revision. Late frames from an earlier
        // attempt cannot satisfy or reset a receiver waiting for the new attempt.
        offer.revision = (offer.revision << 32) | attempt;
        return offer;
    }

    bool authorize_bhs(const bhs_native::LobbyPlayers& players, std::uintptr_t peer) const noexcept {
        if (thread.load(std::memory_order_relaxed) != GetCurrentThreadId() || !bhs_round.offer ||
            bhs_round.lobby != last_id) return false;
        try {
            const auto service = game_lobby_service();
            if (!service || read<Lobby>(service + 0x46c) != last_lobby) return false;
            if (player_id(players.local + 0x2c) != bhs_round.local || player_id(players.owner + 0x2c) != bhs_round.owner)
                return false;
            if (players.local != players.owner)
                return peer == players.owner && !bhs_round.announced.empty() && bhs_round.bytes.empty();
            const auto found = bhs_round.peers.find(player_id(peer + 0x2c));
            return found != bhs_round.peers.end() && found->second.player == peer && !found->second.ready.empty();
        } catch (...) { return false; }
    }

    void receive_bhs(const bhs_native::LobbyPlayers& players, std::uintptr_t peer,
                     std::span<const std::uint8_t> bytes) noexcept {
        if (players.local == players.owner || peer != players.owner) return;
        auto& current = bhs_round;
        try {
            switch (current.receiver.receive(current.lobby, current.owner, bytes)) {
            case bhs_transfer::ReceiveResult::complete:
                current.bytes = current.receiver.take_verified_bytes();
                runtime_event("MPFINGERPRINT bhs_transfer=verified bytes=" + std::to_string(current.bytes.size()));
                break;
            case bhs_transfer::ReceiveResult::receiving:
                current.bhs_progress = GetTickCount64();
                break;
            case bhs_transfer::ReceiveResult::rejected:
                current.bytes.clear();
                current.bhs_progress = 0;
                ++current.attempt;
                break;
            default: break;
            }
        } catch (...) {
            current.receiver.reset();
            current.bytes.clear();
            current.bhs_progress = 0;
            ++current.attempt;
        }
    }

    BhsLobbyOffer poll_bhs_transfer(Lobby lobby, const BhsLobbyQuery& query,
                                    const EntityName& owner, const EntityName& local,
                                    const std::vector<EntityName>& members, std::uint64_t now, bool read_only) {
        auto& current = bhs_round;
        std::string selection;
        append_field(selection, query.lobby);
        append_field(selection, query.owner);
        append_field(selection, std::string_view(query.selection, query.selection_size));
        append_field(selection, query.replay_manifest ? query.replay_manifest : "");
        const auto scope = hash_text(selection);
        if (scope != current.scope || current.local != query.local) {
            current = {};
            current.lobby = query.lobby;
            current.owner = query.owner;
            current.local = query.local;
            current.scope = scope;
        }
        const auto key = scope + ':';
        const auto previous = property(lobby, owner.native(), bhs_key, 256);
        if (current.local != current.owner) {
            if (!previous || !previous->starts_with(key) || *previous == key + "ordinary") {
                current.offer.reset();
                current.receiver.reset();
                current.bytes.clear();
                current.announced.clear();
                return BhsLobbyOffer::ordinary;
            }
            const auto payload = std::string_view(*previous).substr(key.size());
            const auto offer = decode_bhs_offer(payload);
            if (!offer || offer->revision > UINT32_MAX) {
                current.offer.reset();
                current.receiver.reset();
                current.bytes.clear();
                current.announced.clear();
                return payload == "pending" ? BhsLobbyOffer::pending : BhsLobbyOffer::refused;
            }
            if (current.offer != offer) {
                current.bytes.clear();
                current.bhs_progress = 0;
                current.attempt = 0;
            }
            current.offer = offer;
            current.announced = *previous;
            if (!current.bytes.empty()) return BhsLobbyOffer::verified;
            if (read_only) return BhsLobbyOffer::pending;
            if (current.bhs_progress && now - current.bhs_progress > 10000) {
                ++current.attempt;
                current.bhs_progress = 0;
                runtime_event("MPFINGERPRINT bhs_transfer=retry");
            }
            if (!current.receiver.expect(current.lobby, current.owner, bhs_attempt(*offer, current.attempt)))
                return BhsLobbyOffer::refused;
            const auto ready = current.announced + ':' + std::to_string(current.attempt);
            if (!current.bhs_progress && property(lobby, local.native(), bhs_key, 256) == ready)
                current.bhs_progress = now;
            advertise_bhs(lobby, local, now, ready, false);
            return BhsLobbyOffer::pending;
        }

        const std::uint8_t* bytes{};
        std::uint32_t count{};
        const auto requested = read_host_bhs(&query, &bytes, &count);
        if (requested != BhsLobbyOffer::verified) {
            current.offer.reset();
            current.bytes.clear();
            current.peers.clear();
            const auto advertised = key + (requested == BhsLobbyOffer::ordinary ? "ordinary" :
                                            requested == BhsLobbyOffer::pending ? "pending" : "refused");
            advertise_bhs(lobby, local, now, advertised, read_only);
            return previous == advertised ? requested : BhsLobbyOffer::pending;
        }
        if (!bytes || !count || count > replay_archive::max_bhs_bundle_size) return BhsLobbyOffer::refused;
        const std::span data(bytes, count);
        if (!current.offer || !std::ranges::equal(current.bytes, data)) {
            if (read_only) return BhsLobbyOffer::pending;
            current.peers.clear();
            current.bytes.clear();
            current.offer.reset();
            if (!replay_archive::decode_bhs_bundle(data)) return BhsLobbyOffer::refused;
            current.bytes.assign(data.begin(), data.end());
            current.offer = bhs_transfer::make_offer(++next_bhs_revision, current.bytes);
            if (!current.offer) return BhsLobbyOffer::refused;
            runtime_event("MPFINGERPRINT bhs_transfer=offered bytes=" + std::to_string(current.bytes.size()));
        }
        current.announced = key + encode_bhs_offer(*current.offer);
        advertise_bhs(lobby, local, now, current.announced, read_only);
        if (previous != current.announced) return BhsLobbyOffer::pending;
        if (read_only) return BhsLobbyOffer::verified;

        // Enumerate only current authenticated lobby members that explicitly
        // acknowledged this exact offer before attempting to send any bytes.
        const auto prefix = current.announced + ':';
        std::map<std::string, BhsPeer, std::less<>> next;
        const auto system = read<std::uint32_t>(rise + 0xa335c8);
        if (!system || read<std::uint32_t>(system) != net + 0x7637c) return BhsLobbyOffer::pending;
        const auto players = read<std::uint32_t>(system + 4);
        if (!players || players > 8) return BhsLobbyOffer::pending;
        for (std::uint32_t index = 0; index < players; ++index) {
            const auto player = read<std::uint32_t>(system + 8 + index * 4);
            if (!player || read<std::uint32_t>(player) != net + 0x77c98) continue;
            auto id = player_id(player + 0x2c);
            if (id == current.local) continue;
            const auto member = std::ranges::find(members, id, &EntityName::id);
            if (member == members.end() || std::ranges::find(member + 1, members.end(), id, &EntityName::id) != members.end()) continue;
            const auto native = member->native();
            std::uint32_t connection{};
            if (FAILED(sdk.member_status(lobby, &native, &connection)) || connection != 1) continue;
            const auto ready = property(lobby, native, bhs_key, 256);
            if (!ready || !ready->starts_with(prefix)) continue;
            std::uint32_t attempt{};
            const auto end = ready->data() + ready->size();
            const auto parsed = std::from_chars(ready->data() + prefix.size(), end, attempt);
            if (parsed.ec != std::errc{} || parsed.ptr != end) continue;
            const auto prior = current.peers.find(id);
            auto sent = prior != current.peers.end() && prior->second.ready == *ready && prior->second.player == player
                ? prior->second.sent : 0u;
            next.emplace(std::move(id), BhsPeer{player, *ready, sent, attempt});
        }
        current.peers.swap(next);
        for (auto& [id, peer] : current.peers) {
            const auto offer = bhs_attempt(*current.offer, peer.attempt);
            for (int i = 0; i < 16 && peer.sent < current.bytes.size(); ++i) {
                const auto packet = bhs_transfer::encode_chunk(offer, peer.sent, current.bytes);
                if (!bhs_transport.send(peer.player, packet)) break;
                peer.sent += static_cast<std::uint32_t>(std::min(bhs_transfer::chunk_size, current.bytes.size() - peer.sent));
            }
        }
        return BhsLobbyOffer::verified;
    }

    HRESULT send_properties(Lobby lobby, const EntityName& local, const Writes& writes) const {
        std::vector<const char*> keys, values;
        for (const auto& [key, value] : writes) {
            keys.push_back(key);
            values.push_back(value ? value->c_str() : nullptr);
        }
        const MemberUpdate update{static_cast<std::uint32_t>(keys.size()), keys.data(), values.data()};
        const auto entity = local.native();
        return sdk.post(lobby, &entity, nullptr, &update, nullptr);
    }

    void post(Lobby lobby, const EntityName& local, std::uint64_t now, const Writes& writes) {
        if (writes.empty()) {
            pacer.idle();
            return;
        }
        std::string signature, keys;
        for (const auto& [key, value] : writes) {
            append_field(signature, key);
            signature += value ? 's' : '-';
            if (value) append_field(signature, *value);
            keys += (keys.empty() ? "" : ",") + std::string(key);
        }
        const auto entity = local.native();
        const bool landed = std::ranges::all_of(last_writes, [&](const auto& write) {
            return property(lobby, entity, write.first, 1000) == write.second;
        });
        if (!pacer.admit(std::move(signature), landed, now)) return;
        last_writes = writes;
        const auto hr = send_properties(lobby, local, writes);
        if (SUCCEEDED(hr)) runtime_event("MPFINGERPRINT published round=" + std::to_string(round) + " keys=" + keys);
        else runtime_event("MPFINGERPRINT submit_rejected hr=" + std::to_string(static_cast<std::uint32_t>(hr)));
    }

    diagnostics::Inventory diagnostic_inventory() const {
        diagnostics::Inventory inventory{content->details, {}};
        for (const auto& item : active_package_content->details)
            inventory.active.push_back({item.id, item.digest});
        // Include registration differences even when a declared package is
        // inactive on both peers. These records follow the native package order.
        std::string_view registrations(active_packages.registration);
        constexpr std::string_view header = "resolver-v2\nregistration\n";
        if (registrations.starts_with(header)) {
            registrations.remove_prefix(header.size());
            while (!registrations.empty()) {
                const auto end = registrations.find('\n');
                if (end == registrations.npos) break;
                const auto record = registrations.substr(0, end);
                const auto tab = record.find('\t');
                if (tab != record.npos)
                    inventory.active.push_back({"state:" + std::string(record.substr(0, tab)),
                                                hash_text(record.substr(tab + 1))});
                registrations.remove_prefix(end + 1);
            }
        }
        if (!content->gameplay.supplement.empty()) inventory.active.push_back({"snapshot", content->gameplay.supplement});
        return inventory;
    }

    std::optional<diagnostics::Packet> read_details(Lobby lobby, const EntityName& member,
                                                   const std::string& binding) const {
        const auto entity = member.native();
        std::array<std::string, diagnostics::max_chunks> chunks;
        for (std::size_t i = 0; i < chunks.size(); ++i) {
            auto value = property(lobby, entity, detail_keys[i], diagnostics::max_chunk_bytes);
            if (value) chunks[i] = std::move(*value);
        }
        return diagnostics::decode(binding, chunks);
    }

    void remove_detail_properties(Lobby lobby, const EntityName& local, Writes& writes,
                                  std::size_t first = 0) const {
        const auto entity = local.native();
        for (std::size_t i = first; i < detail_keys.size(); ++i)
            if (property(lobby, entity, detail_keys[i], diagnostics::max_chunk_bytes))
                writes.emplace_back(detail_keys[i], std::nullopt);
    }

    bool detail_properties_fit(Lobby lobby, const EntityName& local, const Writes& writes) const {
        const auto entity = local.native();
        std::uint32_t count{};
        const char* const* borrowed{};
        if (FAILED(sdk.property_keys(lobby, &entity, &count, &borrowed)) ||
            count > 30 || (count && !borrowed)) return false;

        // Copy SDK-owned keys before asking the SDK for their values.
        std::vector<std::string> keys;
        for (std::uint32_t i = 0; i < count; ++i) {
            if (!borrowed[i]) return false;
            const auto length = strnlen_s(borrowed[i], 31);
            if (!length || length > 30) return false;
            const std::string_view key(borrowed[i], length);
            if (std::ranges::none_of(writes, [&](const auto& change) { return key == change.first; }))
                keys.emplace_back(key);
        }

        // PlayFab shares the 30-key/4096-byte member quota with the game.
        // Leave room for handshake records and native updates during a conflict.
        std::size_t used_keys = keys.size(), used_bytes = 0;
        for (const auto& key : keys) {
            const auto value = property(lobby, entity, key.c_str(), 1000);
            if (!value) return false;
            used_bytes += value->size();
        }
        for (const auto& [key, value] : writes) {
            if (!value) continue;
            ++used_keys;
            used_bytes += value->size();
        }
        return used_keys <= 26 && used_bytes <= 3584;
    }

    profiles::Chunks profile_chunks(Lobby lobby, const EntityName& owner) const {
        profiles::Chunks chunks;
        for (std::size_t i = 0; i < chunks.size(); ++i)
            chunks[i] = property(lobby, owner.native(), profiles::keys[i], profiles::chunk_size).value_or("");
        return chunks;
    }

    // Send the offer and any conflict details as one budgeted update. A smaller
    // diagnostic packet explicitly flags omitted entries to the receiving peer.
    void publish_offer(Lobby lobby, const EntityName& local, const std::string& scope, const std::string& binding,
                       bool conflict, std::uint64_t now) {
        const auto offers = channel.offers(scope);
        const auto signature = binding + hash_text(offers.required + "." + offers.full) + (conflict ? "1" : "0");
        if (signature == offer_signature && now < next_offer) return;
        offer_signature = signature;
        next_offer = now + 5000;
        const auto previous = profile_chunks(lobby, local);
        const auto inventory = conflict ? diagnostic_inventory() : diagnostics::Inventory{};
        for (int mode = offers.full.empty() ? 1 : 2; mode >= 0; --mode) {
            const auto payload = mode ? profiles::encode(scope + binding, offers.required,
                mode == 2 ? std::string_view(offers.full) : std::string_view{}, hash_text) : profiles::Chunks{};
            if (mode && payload.front().empty()) continue;
            Writes offer_writes;
            for (std::size_t i = 0; i < payload.size(); ++i) {
                if (payload[i] == previous[i]) continue;
                if (payload[i].empty()) offer_writes.emplace_back(profiles::keys[i], std::nullopt);
                else offer_writes.emplace_back(profiles::keys[i], payload[i]);
            }
            for (auto limit = diagnostics::max_chunks; limit; --limit) {
                auto writes = offer_writes;
                if (conflict) {
                    const auto chunks = diagnostics::encode(binding, inventory, limit);
                    for (std::size_t i = 0; i < chunks.size(); ++i)
                        if (property(lobby, local.native(), detail_keys[i], diagnostics::max_chunk_bytes) != chunks[i])
                            writes.emplace_back(detail_keys[i], chunks[i]);
                    remove_detail_properties(lobby, local, writes, chunks.size());
                }
                if (writes.empty()) return;
                if (detail_properties_fit(lobby, local, writes)) {
                    if (FAILED(send_properties(lobby, local, writes)))
                        runtime_event("MPFINGERPRINT lobby profile update rejected");
                    else runtime_event("MPFINGERPRINT lobby profile mode=" + std::to_string(mode));
                    return;
                }
                if (!conflict) break;
            }
        }
    }

    void publish_details(Lobby lobby, const EntityName& local, std::string_view session,
                         const diagnostics::Inventory& inventory, std::uint64_t now) {
        const auto binding = details_binding(content->gameplay.installed, session);
        if (visible_details_binding == binding) return;
        if (read_details(lobby, local, binding)) {
            visible_details_binding = binding;
            runtime_event("MPFINGERPRINT diagnostics visible round=" + std::to_string(round));
            return;
        }
        if (now < next_details_post) return;
        next_details_post = now + 5000;
        const auto chunks = diagnostics::encode(binding, inventory);
        Writes writes;
        for (std::size_t i = 0; i < chunks.size(); ++i) writes.emplace_back(detail_keys[i], chunks[i]);
        if (writes.empty()) return;
        remove_detail_properties(lobby, local, writes, chunks.size());
        if (!detail_properties_fit(lobby, local, writes)) return;
        const auto status = send_properties(lobby, local, writes);
        if (FAILED(status))
            runtime_event("MPFINGERPRINT diagnostics submit_rejected hr=" + std::to_string(static_cast<std::uint32_t>(status)));
    }

    std::wstring mod_name(std::string_view id) const {
        if (id == "snapshot") return german_messages() ? L"Zusatzdaten (Match.ronmods)" : L"Additional data (Match.ronmods)";
        const auto separator = id.find(':');
        if (separator == id.npos) return additive_mods::to_wide(id);
        const auto kind = id.substr(0, separator);
        id.remove_prefix(separator + 1);
        if (kind == "workshop") return L"Steam Workshop #" + additive_mods::to_wide(id);
        if (kind == "declared" || kind == "state") {
            if (const auto named = content->names.find(id); named != content->names.end() && !named->second.empty())
                return named->second;
        }
        return additive_mods::to_wide(id);
    }

    std::wstring difference_text(const diagnostics::Difference& difference) const {
        const bool german = german_messages();
        auto label = chat_text(mod_name(difference.id), 46);
        switch (difference.change) {
        case diagnostics::Change::missing_locally:
            return label + (difference.active ? (german ? L" – lokal nicht aktiv" : L" – not active locally")
                                              : (german ? L" – fehlt bei dir" : L" – missing locally"));
        case diagnostics::Change::missing_remotely:
            return label + (difference.active ? (german ? L" – beim Mitspieler nicht aktiv" : L" – not active for a peer")
                                              : (german ? L" – fehlt beim Mitspieler" : L" – missing for a peer"));
        case diagnostics::Change::order:
            return label + (german ? L" – andere Ladereihenfolge" : L" – different load order");
        case diagnostics::Change::different:
            if (difference.id.starts_with("state:"))
                return label + (german ? L" – anders aktiviert" : L" – different activation");
            return label + (german ? L" – Version, Inhalt oder Einstellungen abweichend" : L" – version, content or settings differ");
        }
        return label;
    }

    void report_conflicts(Lobby lobby, const exchange::View& view, const exchange::ExchangeResult& result,
                          const diagnostics::Inventory& inventory, const std::vector<EntityName>& peers,
                          const std::map<std::string, std::string>& installations,
                          const std::vector<std::string>& conflicting) {
        std::vector<diagnostics::Difference> all_differences;
        std::vector<std::string> log;
        bool incomplete = false;
        for (const auto& id : conflicting) {
            const auto installation = installations.find(id);
            const auto member = std::ranges::find(view.members, id, &exchange::Member::id);
            const auto peer = std::ranges::find_if(peers, [&](const EntityName& name) { return name.key() == id; });
            std::optional<diagnostics::Packet> packet;
            if (installation != installations.end() && member != view.members.end() && member->property &&
                peer != peers.end() && exchange::has_current_record(result, id))
                packet = read_details(lobby, *peer, details_binding(installation->second, *member->property));

            if (!packet || !packet->complete) {
                incomplete = true;
                log.push_back(packet ? "peer inventory truncated" : "peer inventory unavailable");
            }
            if (!packet) continue;
            const auto differences = diagnostics::compare(inventory, *packet);
            for (const auto& difference : differences) {
                all_differences.push_back(difference);
                log.push_back(std::string(difference.active ? "active " : "installed ") + difference.id +
                              " " + std::string(change_code(difference.change)));
            }
            if (differences.empty() && packet->complete)
                log.push_back("no package-level difference in peer inventory; compare session selection and additional inputs");
        }

        const auto summary = diagnostics::lobby_summary(all_differences);
        std::vector<std::wstring> next_lines;
        constexpr std::size_t chat_limit = 4;
        for (const auto& difference : summary) {
            if (next_lines.size() == chat_limit) break;
            next_lines.push_back(difference_text(difference));
        }
        if (summary.size() > chat_limit)
            next_lines.emplace_back(german_messages() ? L"Weitere Abweichungen stehen im Launcher-Protokoll."
                                                      : L"More differences are listed in the launcher log.");
        if (incomplete)
            next_lines.emplace_back(german_messages() ? L"Modliste vom Mitspieler unvollständig. Details im Launcher-Protokoll."
                                                      : L"Peer mod list incomplete. See the launcher log for details.");
        if (next_lines.empty())
            next_lines.emplace_back(german_messages() ? L"Details zu Auswahl und Zusatzdaten stehen im Launcher-Protokoll."
                                                      : L"See the launcher log for selection and additional data.");
        detail_lines = std::move(next_lines);
        named_conflicts = !summary.empty();
        if (log != logged_conflicts) {
            logged_conflicts = std::move(log);
            for (const auto& entry : logged_conflicts) runtime_event("MPFINGERPRINT conflict " + entry);
            if (incomplete) {
                for (const auto& item : inventory.installed)
                    runtime_event("MPFINGERPRINT local installed " + item.id + " " + item.digest);
                for (const auto& item : inventory.active)
                    runtime_event("MPFINGERPRINT local active " + item.id + " " + item.digest);
            }
        }
    }

    std::vector<std::wstring> lobby_details(Notice current) const {
        std::vector<std::wstring> lines;
        if (current == Notice::install_mismatch || current == Notice::session_mismatch) lines = detail_lines;
        if (current == Notice::missing)
            lines.emplace_back(german_messages() ? L"Alle Spieler müssen mit aktiver Mod-Prüfung erneut beitreten."
                                                : L"All players must rejoin with mod checking enabled.");
        if (current == Notice::local_error) {
            const auto& error = !package_projection_error.empty() ? package_projection_error :
                !package_inspection_error.empty() ? package_inspection_error : inspection_error;
            if (german_messages() && error == "Unsupported session snapshot format")
                lines.emplace_back(L"Die .ronmods-Datei neben dem Profil hat ein ungültiges Format.");
            else if (german_messages() && error.starts_with("Selected Workshop package is missing or ambiguous: "))
                lines.push_back(L"Ausgewählte Workshop-Mod fehlt oder ist mehrfach installiert: #" +
                                additive_mods::to_wide(error.substr(error.find_last_of(' ') + 1)));
            else if (german_messages() && error.starts_with("Selected Workshop package is disabled or has the wrong type: "))
                lines.push_back(L"Ausgewählte Workshop-Mod ist deaktiviert oder hat den falschen Typ: #" +
                                additive_mods::to_wide(error.substr(error.find_last_of(' ') + 1)));
            else if (!error.empty()) lines.push_back(chat_text(additive_mods::to_wide(error)));
        }
        if (current == Notice::install_mismatch || current == Notice::session_mismatch ||
            current == Notice::local_error || current == Notice::timeout) {
            lines.emplace_back(german_messages() ? L"Launcher-Protokoll (vollständiger Pfad):" : L"Launcher log (full path):");
            // Divide long paths into display lines without omitting any characters.
            for (std::size_t start = 0; start < log_path.size();) {
                auto count = (std::min)(std::size_t{76}, log_path.size() - start);
                if (start + count < log_path.size()) {
                    const auto separator = log_path.find_last_of(L"\\/", start + count - 1);
                    if (separator != std::wstring::npos && separator > start + count / 2)
                        count = separator - start + 1;
                    if (log_path[start + count - 1] >= 0xd800 && log_path[start + count - 1] <= 0xdbff) --count;
                }
                lines.push_back(log_path.substr(start, count));
                start += count;
            }
        }
        return lines;
    }

    void show_quickmatch_rejection(exchange::Status status) const noexcept try {
        const bool german = german_messages();
        std::wstring message;
        switch (status) {
        case exchange::Status::mismatch:
            message = german ? L"Pflichtmods weichen ab" : L"Required mods differ";
            if (named_conflicts && !detail_lines.empty()) message += L" – " + chat_text(detail_lines.front(), 32);
            break;
        case exchange::Status::incompatible:
            message = german ? L"RONModBase-Version stimmt nicht überein" : L"RONModBase versions differ";
            break;
        case exchange::Status::local_error:
            if (notice == Notice::virtual_xml)
                message = german ? L"Virtuelle XML nur im Solo-Spiel" : L"Virtual XML is Solo only";
            else message = german ? L"Lokale Mods konnten nicht geprüft werden" : L"Could not check local mods";
            break;
        case exchange::Status::unconfirmed:
            message = german ? L"Mod-Bestätigung eines Spielers fehlt" : L"A player's mod confirmation is missing";
            break;
        default:
            message = german ? L"Lobby-Modprüfung nicht abgeschlossen" : L"Lobby mod check did not complete";
            break;
        }
        set_quickmatch_notice(std::move(message), log_path);
    } catch (const std::exception& error) {
        runtime_event(error.what());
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
                          const NativeRoster* native_roster = nullptr, MatchedStart* matched_start = nullptr) {
        // QlocPFMultiplayer holds the game lobby and its authenticated entity inline.
        const auto lobby = *reinterpret_cast<Lobby const*>(self + 0x46c);
        if (lobby != last_lobby) reset(lobby);
        if (!lobby) return exchange::Status::unknown;
        const auto now = GetTickCount64();
        // Required checks read fresh evidence without postponing the SDK
        // dispatch poll. Only dispatch can publish the agreement.
        if (!required) {
            if (now < next_read) return exchange::Status::unknown;
            next_read = now + 250;
        }
        struct ClearAbsentOffer {
            sharing::Channel* pending;
            ~ClearAbsentOffer() { if (pending) pending->clear(); }
        } offer_guard{required ? nullptr : &channel};

        const auto local = *reinterpret_cast<const Entity*>(self + 0x478);
        if (!local.id || !local.type) return exchange::Status::unknown;
        const EntityName local_name{local.id, local.type};
        const char* lobby_id_ptr{};
        if (FAILED(sdk.lobby_id(lobby, &lobby_id_ptr)) || !lobby_id_ptr || !*lobby_id_ptr)
            return exchange::Status::unknown;
        const std::string lobby_id(lobby_id_ptr);
        if (!last_id.empty() && last_id != lobby_id) {
            reset(lobby);
            if (!required) next_read = now + 250;
        }
        last_id = lobby_id;

        const Entity* owner{};
        if (FAILED(sdk.owner(lobby, &owner))) return exchange::Status::unknown;
        if (!owner || !owner->id || !owner->type) {
            // An unowned lobby ends the old host's round even if the same host returns.
            bhs_round = {};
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

        if (!content_available()) {
            agreement.invalidate();
            return inspection_failed ? exchange::Status::local_error : exchange::Status::pending;
        }
        const auto selection = setup_selection(rise);
        const auto withdraw_start = [&](exchange::Status status) {
            agreement.invalidate();
            replay_start.reset();
            notice = status == exchange::Status::local_error ? Notice::local_error : Notice::waiting;
            std::uint32_t connection{};
            if (!required && SUCCEEDED(sdk.member_status(lobby, &local, &connection)) && connection == 1) {
                Writes writes;
                if (property(lobby, local, exchange::property_key, 99))
                    writes.emplace_back(exchange::property_key, std::nullopt);
                if (property(lobby, local, agreement::vote_key, 99))
                    writes.emplace_back(agreement::vote_key, std::nullopt);
                if (local_name.key() == owner_name.key()) {
                    const auto proposal = property(lobby, local, agreement::proposal_key, 101);
                    if (proposal && *proposal != "0") writes.emplace_back(agreement::proposal_key, "0");
                }
                post(lobby, local_name, now, writes);
            }
            return status;
        };
        const auto package_status = check_active_packages(selection);
        if (package_status != exchange::Status::matched)
            return virtual_packages.empty() ? package_status : withdraw_start(package_status);
        const auto& xml = active_package_content->xml;
        if (xml.blocked()) replay_start.reset();
        const auto simulation = mods::effective_gameplay_fingerprint(
            content->gameplay, active_packages.registration, active_package_content->digest);
        std::string_view manifest;
        std::array<char, 65> offered{};
        if (read_replay_offer) {
            switch (read_replay_offer(simulation.c_str(), offered.data())) {
            case ReplayOffer::ordinary: break;
            case ReplayOffer::verified: manifest = {offered.data(), offered.size() - 1}; break;
            case ReplayOffer::pending: return withdraw_start(exchange::Status::pending);
            default: return withdraw_start(exchange::Status::local_error);
            }
        }
        std::string_view bhs;
        std::array<char, 64> scripts{};
        const BhsLobbyQuery query{lobby_id.c_str(), owner_name.id.c_str(), local_name.id.c_str(), selection.scope.c_str(),
            manifest.empty() ? nullptr : offered.data(), static_cast<std::uint32_t>(selection.scope.size()), required != nullptr};
        if (read_host_bhs) {
            switch (poll_bhs_transfer(lobby, query, owner_name, local_name, names, now, required != nullptr)) {
            case BhsLobbyOffer::ordinary: break;
            case BhsLobbyOffer::verified:
                if (!bhs_round.offer || bhs_round.bytes.empty()) return withdraw_start(exchange::Status::local_error);
                bhs = bhs_round.offer->manifest_sha256;
                break;
            case BhsLobbyOffer::pending: return withdraw_start(exchange::Status::pending);
            default: return withdraw_start(exchange::Status::local_error);
            }
        } else if (read_bhs) {
            switch (read_bhs(&query, scripts.data())) {
            case BhsLobbyOffer::ordinary: break;
            case BhsLobbyOffer::verified: bhs = {scripts.data(), scripts.size()}; break;
            case BhsLobbyOffer::pending: return withdraw_start(exchange::Status::pending);
            default: return withdraw_start(exchange::Status::local_error);
            }
        }
        const auto fingerprint = [&]() -> std::optional<std::string> {
            if (bhs.empty()) return agreement::replay_fingerprint(simulation, manifest);
            const auto checked_bhs = agreement::bhs_fingerprint(simulation, bhs);
            return checked_bhs ? agreement::replay_fingerprint(*checked_bhs, manifest) : std::nullopt;
        }();
        if (!fingerprint) return withdraw_start(exchange::Status::local_error);
        exchange::View view{lobby_id, owner_name.key(), local_name.key(), selection.scope, xml.bind(*fingerprint), {}};
#ifdef RONMODBASE_LOAD_PROBE
        if (const auto contract=xml_load_test::pilot_contract(); !contract.empty())
            view.fingerprint=hash_text(view.fingerprint+contract);
#endif
        std::set<std::string> connected;
        std::map<std::string, std::string> installations;
        std::vector<agreement::Vote> votes;
        std::optional<std::string> proposal;
        std::set<std::string> missing;
        std::set<std::string> previous_protocol;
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
            } else if (current.id != view.local) {
                missing.insert(current.id);
                unconfirmed.try_emplace(current.id, now);
                if (property(lobby, native, "ronfixes_install_v1", 64))
                    previous_protocol.insert(current.id);
            }
        }
        std::erase_if(unconfirmed, [&](const auto& value) { return !missing.contains(value.first); });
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
        if (!required && view.local == view.owner) {
            std::string roster;
            for (const auto& member : names) append_field(roster, member.key());
            roster += '|';
            for (const auto& id : connected) append_field(roster, id);
            roster += '|';
            for (const auto& id : canonical) append_field(roster, id);
            pacer.observe_roster(std::move(roster), now);
        }
        auto decision = exchange::Status::unknown;
        agreement::Result agreed;
        const auto local_installation = installations.find(view.local);
        const bool local_confirmed = local_installation != installations.end() &&
            local_installation->second == content->gameplay.installed;
        const auto confirmed_mismatch = [&](const auto& id) {
            return installations.contains(id) && std::ranges::contains(result.mismatching, id);
        };
        const bool installation_difference = std::ranges::any_of(canonical, [&](const auto& id) {
            const auto value = installations.find(id);
            return id != view.local && value != installations.end() && value->second != content->gameplay.installed;
        });
        const bool session_difference = std::ranges::any_of(canonical, confirmed_mismatch);
        const bool incompatible = std::ranges::any_of(canonical, [&](const auto& id) {
            return previous_protocol.contains(id);
        });
        const bool missing_established = std::ranges::any_of(canonical, [&](const auto& id) {
            const auto entry = unconfirmed.find(id);
            return entry != unconfirmed.end() && now - entry->second >= 5000;
        });
        const bool all_present = !canonical.empty() && local_confirmed &&
            std::ranges::all_of(canonical, [&](const auto& id) { return installations.contains(id); });
        // A temporary loss of the required roster or its installation evidence withdraws an existing proposal.
        const bool can_agree = !xml.blocked() && all_present && !installation_difference && !session_difference;
        agreed = agreement.poll(view, can_agree ? result : exchange::ExchangeResult{}, canonical, proposal,
                                votes, can_agree, fresh_challenge);
        if (installation_difference || session_difference) decision = exchange::Status::mismatch;
        else if (incompatible) decision = exchange::Status::incompatible;
        else if (missing_established) decision = exchange::Status::unconfirmed;
        else if (xml.blocked()) {
            // Keep exchanging fingerprints, but never grant a permit for a late XML import.
            decision = exchange::Status::local_error;
        }
        else if (can_agree) decision = agreed.status;
        else if (!canonical.empty()) decision = exchange::Status::pending;
        decision = xml.gate(decision);
#ifdef RONMODBASE_LOAD_PROBE
        if (matched_start && native_roster && decision == exchange::Status::matched) {
            std::string info = "XMLLOAD phase=roster lobby=" + hash_text(lobby_id) +
                " owner=" + hash_text(view.owner) + " local=" + hash_text(view.local) +
                " selection=" + hash_text(selection.scope) + " mod=" + std::to_string(selection.game_mod) +
                " scenario=" + std::to_string(selection.scenario_mod) + " manifest=" + hash_text(manifest);
            for (const auto& member : canonical) info += " peer=" + hash_text(member);
            runtime_event(info);
            if (proposal && selection.game_mod == 3866522183ULL && !selection.scenario_mod && bhs.empty())
                arm_measurement(lobby, view, lobby_id, canonical, *proposal, selection.scope, manifest);
        }
#endif
        if (matched_start && native_roster && decision == exchange::Status::matched)
            *matched_start = {simulation, std::string(manifest), std::string(bhs), native_roster->owner_player,
                confirmed_host_seat(rise, *native_roster), native_roster->local_owner};
        if (!required && last_agreement != decision) {
            last_agreement = decision;
            runtime_event("MPFINGERPRINT agreement=" + std::string(status_name(decision)));
        }
        if (installation_difference) notice = Notice::install_mismatch;
        else if (session_difference) notice = Notice::session_mismatch;
        else if (incompatible) notice = Notice::incompatible;
        else if (missing_established) notice = Notice::missing;
        else if (xml.blocked()) notice = Notice::virtual_xml;
        else if (decision == exchange::Status::matched) notice = Notice::matched;
        else notice = Notice::waiting;

        std::vector<std::string> conflicting;
        if (installation_difference || session_difference) {
            for (const auto& id : canonical) {
                const auto installation = installations.find(id);
                if (id != view.local && installation != installations.end() &&
                    (installation->second != content->gameplay.installed || confirmed_mismatch(id)))
                    conflicting.push_back(id);
            }
        }
        std::ranges::sort(conflicting);
        std::string current_scope;
        if (!conflicting.empty()) {
            append_field(current_scope, view.fingerprint);
            append_field(current_scope, view.scope);
            append_field(current_scope, view.owner);
            for (const auto& id : conflicting) {
                append_field(current_scope, id);
                append_field(current_scope, installations.at(id));
                const auto member = std::ranges::find(view.members, id, &exchange::Member::id);
                if (member != view.members.end() && member->property && exchange::has_current_record(result, id))
                    append_field(current_scope, *member->property);
                else append_field(current_scope, {});
            }
        }
        if (current_scope != conflict_scope) {
            conflict_scope = std::move(current_scope);
            named_conflicts = false;
            detail_lines.clear();
            logged_conflicts.clear();
        }

        if (!required && connected.contains(view.local)) {
            Writes writes;
            if (!local_confirmed)
                writes.emplace_back(exchange::installation_key, content->gameplay.installed);
            if (result.desired_property) writes.emplace_back(exchange::property_key, *result.desired_property);
            if (agreed.propose) writes.emplace_back(agreement::proposal_key, *agreed.propose);
            if (xml.blocked()) {
                if (property(lobby, local, agreement::vote_key, 99))
                    writes.emplace_back(agreement::vote_key, std::nullopt);
            } else if (agreed.vote) writes.emplace_back(agreement::vote_key, *agreed.vote);
            // A former owner can stay in the same lobby. Withdraw its properties
            // even though readers already require the current owner's record.
            if (view.local != view.owner && (!offer_signature.empty() || now >= next_offer)) {
                offer_signature.clear();
                next_offer = now + 5000;
                try {
                    for (const auto key : profiles::keys)
                        if (property(lobby, local, key, profiles::chunk_size)) writes.emplace_back(key, std::nullopt);
                } catch (...) { runtime_event("MPFINGERPRINT profile cleanup unavailable"); }
            }
            if (conflicting.empty() && (!writes.empty() || now >= next_details_cleanup)) {
                // Optional properties share the member's quota. Release them
                // together with the authoritative update when possible.
                next_details_cleanup = now + 5000;
                visible_details_binding.clear();
                try { remove_detail_properties(lobby, local_name, writes); }
                catch (...) { runtime_event("MPFINGERPRINT diagnostic cleanup unavailable"); }
            }
            post(lobby, local_name, now, writes);
            bool host_sharing = false;
            try {
                const auto owner_record = std::ranges::find(view.members, view.owner, &exchange::Member::id);
                if (now < setup_until && owner_and_local_match && std::ranges::contains(canonical, view.local) &&
                    connected.contains(view.owner) && owner_record != view.members.end()) {
                    const auto scope = details_binding(view.lobby, view.owner);
                    const bool current = installations.contains(view.owner) && owner_record->property &&
                        exchange::has_current_record(result, view.owner);
                    host_sharing = view.local == view.owner;
                    if (host_sharing) {
                        channel.update(true, scope, {}, {});
                        // A join rotates the challenge that binds the offer, so an
                        // offer without a recipient would never be read.
                        if (writes.empty() && local_confirmed && current && connected.size() > 1)
                            publish_offer(lobby, local_name, scope, details_binding(installations.at(view.owner),
                                *owner_record->property), !conflicting.empty(), now);
                    } else if (current) {
                        const auto binding = details_binding(installations.at(view.owner), *owner_record->property);
                        const auto offer = profiles::decode(scope + binding, profile_chunks(lobby, owner_name), hash_text);
                        channel.update(false, scope, offer.required, offer.full);
                    } else channel.clear();
                    offer_guard.pending = nullptr;
                }
            } catch (...) { runtime_event("MPFINGERPRINT lobby profile unavailable"); }
            try {
                const auto local_member = std::ranges::find(view.members, view.local, &exchange::Member::id);
                if (conflicting.empty()) return decision;
                const bool can_publish = writes.empty() && local_confirmed && local_member != view.members.end() &&
                    local_member->property && exchange::has_current_record(result, view.local) &&
                    visible_details_binding != details_binding(content->gameplay.installed, *local_member->property);
                const auto inventory = diagnostic_inventory();
                report_conflicts(lobby, view, result, inventory, names, installations, conflicting);
                // Do not queue optional diagnostic updates ahead of a handshake update.
                if (can_publish && !host_sharing) publish_details(lobby, local_name, *local_member->property, inventory, now);
            } catch (const std::exception& error) {
                runtime_event("MPFINGERPRINT optional diagnostics: " + std::string(error.what()));
            }
        }
        return decision;
    }

    std::uint32_t game_lobby_service() const {
        const auto service = proxy + 0xc3a88;
        if (read<std::uint32_t>(service) != proxy + 0x9adc4) return 0;
        const auto qloc = service + 0x2c8;
        return read<std::uint32_t>(qloc + 0x46c) ? qloc : 0;
    }

    exchange::Status check_participants(std::uint32_t qloc, bool require_full = false,
                                        MatchedStart* matched_start = nullptr) {
        if (matched_start) *matched_start = {};
        if (thread.load(std::memory_order_relaxed) != GetCurrentThreadId() || busy) return exchange::Status::unknown;
        const auto roster = network_roster(rise, net, require_full);
        if (roster.players.empty()) return exchange::Status::unknown;
        std::vector<std::string> humans;
        for (const auto& [id, observer] : roster.players)
            if (!observer) humans.push_back(id);
        const Polling polling(busy);
        try {
            return poll(reinterpret_cast<const std::uint8_t*>(qloc), &humans, &roster, matched_start);
        } catch (const std::exception& error) {
            runtime_event(error.what());
            agreement.invalidate();
            notice = Notice::local_error;
            return exchange::Status::local_error;
        }
    }

    exchange::StartDecision automatic_decision(AutomaticPath path, std::uint32_t qloc) {
        const auto lobby = read<Lobby>(qloc + 0x46c);
        if (last_lobby != lobby) reset(lobby);
        const auto now = GetTickCount64();
        auto& attempt = automatic[static_cast<std::size_t>(path)];
        if (now >= attempt.next_read || attempt.status == exchange::Status::matched) {
            try {
                attempt.status = check_participants(qloc, path == AutomaticPath::quickmatch);
            } catch (...) {
                attempt.status = exchange::Status::local_error;
                notice = Notice::local_error;
            }
            attempt.next_read = now + 250;
        }
        const auto decision = attempt.window.check(attempt.status, now, 15000);
        if (attempt.last_decision != decision) {
            if (decision == exchange::StartDecision::reject)
                timeout_notice_until = now + 8000;
            else if (decision == exchange::StartDecision::proceed)
                timeout_notice_until = 0;
            attempt.last_decision = decision;
            const auto route = path == AutomaticPath::quickmatch ? "quickmatch" :
                path == AutomaticPath::legacy ? "legacy_quickmatch" : "countdown";
            runtime_event("MPFINGERPRINT automatic=" + std::string(route) +
                " state=" + std::string(status_name(attempt.status)) +
                (decision == exchange::StartDecision::reject ? " start=rejected" : ""));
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
#ifdef RONMODBASE_LOAD_PROBE
    active->sample_transport(reinterpret_cast<const std::uint8_t*>(context.esi));
#endif
    try { active->poll(reinterpret_cast<const std::uint8_t*>(context.esi)); }
    catch (...) {
        active->exchange.reset();
        active->agreement.invalidate();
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
        // PlayFab's NetSys or a live PlayFab lobby identifies the Steam multiplayer route.
        const auto system = read<std::uint32_t>(state.rise + 0xa335c8);
        if (!state.game_lobby_service() && (!state.net || !system ||
            read<std::uint32_t>(system) != state.net + 0x7637c)) return;
        if (state.thread.load(std::memory_order_relaxed) == GetCurrentThreadId() && !state.busy && state.net) {
            const auto service = state.proxy + 0xc3a88;
            if (read<std::uint32_t>(service) == state.proxy + 0x9adc4) {
                const auto roster = network_roster(state.rise, state.net);
                const auto humans = native_humans(state.rise, roster);
                if (!humans.empty()) {
                    // This call reads one fresh SDK view. Any publication remains on the
                    // dispatch hook so retries cannot queue requests from the Start handler.
                    const Polling polling(state.busy);
                    status = state.poll(reinterpret_cast<const std::uint8_t*>(service + 0x2c8), &humans, &roster);
                }
            }
        }
    } catch (...) {
        status = exchange::Status::local_error;
        state.notice = Notice::local_error;
    }

    if (status == exchange::Status::matched) {
        runtime_event("MPFINGERPRINT prestart=matched");
    } else {
        context.esi = 0;
        if (status == exchange::Status::unknown) {
            state.notice = Notice::waiting;
            state.timeout_notice_until = GetTickCount64() + 5000;
        }
        runtime_event("MPFINGERPRINT prestart=held state=" + std::string(status_name(status)));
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
        if (decision == exchange::StartDecision::proceed) {
            set_quickmatch_notice({});
            return;
        }
        // Ready is retried by GameSpy. Rejection uses its existing leave and re-search path.
        context.eip = active->rise + 0x55e1e5;
        if (decision == exchange::StartDecision::reject) {
            auto& attempt = active->automatic[static_cast<std::size_t>(AutomaticPath::quickmatch)];
            const auto now = GetTickCount64();
            if (attempt.status == exchange::Status::mismatch && !active->named_conflicts) {
                if (!attempt.notice_until) {
                    active->show_quickmatch_rejection(attempt.status);
                    attempt.notice_until = now + 5000;
                }
                // Allow the optional inventory to arrive without admitting the match.
                if (now < attempt.notice_until) return;
            }
            const auto system = read<std::uint32_t>(active->rise + 0xa335c8);
            if (system && read<std::uint32_t>(system) == active->net + 0x7637c) {
                context.eip = active->rise + 0x55df4f;
                active->show_quickmatch_rejection(attempt.status);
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
        // Keep both roles on the native not-ready path. The Quickmatch host timeout
        // or a native disconnect can end the setup without entering the start barrier.
        if (service && active->automatic_decision(AutomaticPath::legacy, service) != exchange::StartDecision::proceed)
            context.eax = 0;
    } catch (...) {}
}

void retry_legacy(safetyhook::Context& context) noexcept {
    NativeEnvironment environment;
    try {
        if (!active || !callback_thread(*active) || !current_setup(*active, context.esi)) return;
        if (active->game_lobby_service()) {
            active->setup_until = GetTickCount64() + 1000;
            if (context.esi != active->notice_window) {
                active->notice_window = context.esi;
                active->displayed = Notice::none;
                active->displayed_lines.clear();
            }
            const auto current = active->notice == Notice::waiting && GetTickCount64() < active->timeout_notice_until
                ? Notice::timeout : active->notice;
            auto details = active->lobby_details(current);
            if (current != active->displayed || details != active->displayed_lines) {
                const auto text = notice_text(current);
                if (!text.empty()) lobby_notice(active->rise, text);
                for (const auto& line : details) lobby_notice(active->rise, line);
                active->displayed = current;
                active->displayed_lines = std::move(details);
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
        if (!service) return;
        const auto decision = active->automatic_decision(AutomaticPath::legacy, service);
        auto& attempt = active->automatic[static_cast<std::size_t>(AutomaticPath::legacy)];
        if (decision == exchange::StartDecision::proceed) {
            attempt.notice_until = 0;
            attempt.notice_named = false;
            set_quickmatch_notice({});
            return;
        }

        context.eip = active->rise + 0x5767c3;
        if (decision == exchange::StartDecision::reject) {
            const auto now = GetTickCount64();
            if (!attempt.notice_until || (!attempt.notice_named && active->named_conflicts)) {
                // Native stop hides the search window. Keep a fixed grace
                // period that a long path or late diagnostics cannot extend.
                if (!attempt.notice_until) attempt.notice_until = now + 5000;
                active->show_quickmatch_rejection(attempt.status);
                attempt.notice_named = active->named_conflicts;
            }
            if (now < attempt.notice_until) return;
            // Use the native Quickmatch stop path with the same GameSpyQuick
            // object as the displaced call. It leaves the lobby and cancels
            // the connection before the normal process epilogue.
            using Stop = void (__thiscall*)(void*);
            reinterpret_cast<Stop>(active->rise + 0x5754f0)(reinterpret_cast<void*>(context.esi));
            runtime_event("MPFINGERPRINT legacy_quickmatch=cancel");
        }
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
        active->exchange.reset();
        active->agreement.invalidate();
        // The native send sequence publishes the same Ready=1 used by
        // SetupWin's ordinary all-peer countdown cancellation.
        *reinterpret_cast<std::uint8_t*>(context.ecx + 0x3a) = 1;
        context.eip = active->rise + 0x1c322a;
        runtime_event("MPFINGERPRINT countdown=cancel");
    } catch (...) {}
}

void after_network_game(safetyhook::Context&) noexcept {
    if (!active || active->thread.load(std::memory_order_relaxed) != GetCurrentThreadId()) return;
    active->replay_start.reset();
    active->replay_simulation.reset();
    active->host = {};
#ifdef RONMODBASE_LOAD_PROBE
    try { active->measurement.close("network-return"); } catch (...) {}
    active->measurement = {};
    xml_load_test::event("network-return");
#endif
}

void before_network_game(safetyhook::Context& context) noexcept {
    NativeEnvironment environment;
#ifdef RONMODBASE_LOAD_PROBE
    // A private virtual trial must never take an unmanaged entry on a failed check.
    const bool pilot=xml_load_test::pilot_enabled();
    const auto resume=context.eip;
    if (pilot) context.eip=reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr))+0x187688;
#endif
    if (!active || !active->net) return;
    const auto thread = GetCurrentThreadId();
    if (active->thread.load(std::memory_order_relaxed) == thread) {
        active->setup_until = 0;
        active->channel.match_started();
        active->replay_start.reset();
        active->replay_simulation.reset();
        active->host = {};
    }
    bool managed = false;
    try {
        if (!context.esi || context.ecx != context.esi ||
            context.esi != read<std::uint32_t>(active->rise + 0x8061ec)) return;
        const auto system = read<std::uint32_t>(active->rise + 0xa335c8);
        if (!system || read<std::uint32_t>(system) != active->net + 0x7637c) return;
        const auto service = active->game_lobby_service();
        if (!service) return;
        managed = true;
#ifdef RONMODBASE_LOAD_PROBE
        if (!xml_load_test::event("network-allowed")) {
            runtime_event("MPFINGERPRINT network_entry=rejected state=probe_quarantine");
            context.eip = active->rise + 0x187688;
            return;
        }
#endif
        MatchedStart match;
        const auto status = active->check_participants(service, false, &match);
        if (status == exchange::Status::matched) {
            const auto consume_scripts = [&]() {
                if (active->consume_wire_bhs) {
                    if (match.bhs.empty()) return active->consume_wire_bhs(context.esi, nullptr, 0) != 0;
                    const auto& transfer = active->bhs_round;
                    return transfer.offer && match.bhs == transfer.offer->manifest_sha256 && !transfer.bytes.empty() &&
                        active->consume_wire_bhs(context.esi, transfer.bytes.data(),
                            static_cast<std::uint32_t>(transfer.bytes.size())) != 0;
                }
                return match.bhs.empty() || (active->consume_bhs && active->consume_bhs(context.esi,
                    match.bhs.data(), static_cast<std::uint32_t>(match.bhs.size())) != 0);
            };
            if (!consume_scripts()) {
                runtime_event("MPFINGERPRINT network_entry=rejected state=bhs_sources_unavailable");
                context.eip = active->rise + 0x187688;
                return;
            }
#ifdef RONMODBASE_LOAD_PROBE
            if (pilot && (!active->measurement.armed || !active->measurement.pilot ||
                          active->thread.load(std::memory_order_relaxed)!=thread ||
                          active->measurement.decision.host!=match.local_owner)) return;
#endif
            active->replay_start.grant(match.manifest);
            active->replay_simulation.bind(context.esi, thread, std::move(match.simulation));
            active->host = {context.esi, match.owner_player, {match.owner_seat, match.local_owner}};
#ifdef RONMODBASE_LOAD_PROBE
            const bool entered=xml_load_test::event(match.local_owner ? "mp-host" : "mp-guest");
            if (pilot && !entered) return;
            auto& m = active->measurement;
            if (std::exchange(m.armed, false)) {
                m.running = true;
                m.start = GetTickCount64();
                m.baseline = completion_take();
                try { m.log("begin scope=" + m.ping.scope + " role=" + (match.local_owner ? "host" : "guest")); }
                catch (...) { m.running = false; }
            }
            if (pilot && m.running) context.eip=resume;
#endif
            runtime_event("MPFINGERPRINT network_entry=matched");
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

    auto state = std::make_unique<State>();
    state->game = fs::path(host.game_exe).parent_path();
    if (mod_settings::pilot_mode() == mod_settings::PilotMode::solo) {
        state->virtual_packages = mod_settings::pilot_snapshot(state->game, host.profile);
        runtime_event("MPFINGERPRINT virtual_xml=v1 prepared=" + std::to_string(state->virtual_packages.size()));
    }
    state->log_path = fs::absolute(host.log_path).lexically_normal().wstring();
    state->additive_enabled = host.feature_enabled && host.feature_enabled(host.context, "additive_mods");
    state->rise = reinterpret_cast<std::uint32_t>(GetModuleHandleW(nullptr));
    state->proxy = reinterpret_cast<std::uint32_t>(proxy);
    constexpr std::array<std::uint8_t, 10> quickmatch_stop{0x56, 0x6a, 0x01, 0x8b, 0xf1,
        0xe8, 0xa6, 0xe5, 0xff, 0xff};
    if (read<std::array<std::uint8_t, quickmatch_stop.size()>>(state->rise + 0x5754f0) != quickmatch_stop)
        throw std::runtime_error("Unexpected Quickmatch stop helper bytes");
    if (const auto net = GetModuleHandleW(L"CrossplayNetLib.dll"); net &&
        is_ee2024_net(inspect_binary(module_path(net))))
        state->net = reinterpret_cast<std::uint32_t>(net);
    state->sdk.lobby_id = procedure<decltype(Sdk::lobby_id)>(sdk, "PFLobbyGetLobbyId", 0x13e00);
    state->sdk.owner = procedure<decltype(Sdk::owner)>(sdk, "PFLobbyGetOwner", 0x14f10);
    state->sdk.members = procedure<decltype(Sdk::members)>(sdk, "PFLobbyGetMembers", 0x14b50);
    state->sdk.member_status = procedure<decltype(Sdk::member_status)>(sdk, "PFLobbyGetMemberConnectionStatus", 0x14540);
    state->sdk.property = procedure<decltype(Sdk::property)>(sdk, "PFLobbyGetMemberProperty", 0x14740);
    state->sdk.property_keys = procedure<decltype(Sdk::property_keys)>(sdk, "PFLobbyGetMemberPropertyKeys", 0x14940);
    state->sdk.post = procedure<decltype(Sdk::post)>(sdk, "PFLobbyPostUpdate", 0x15870);
    state_ = std::move(state);
    active = state_.get();
    std::vector<HookRequest> hooks{{"fingerprint_after_lobby_dispatch", 0x31e9c, {0x8b, 0xce, 0xe8, 0xed, 0x40, 0x00, 0x00},
             HookKind::mid_hook, reinterpret_cast<void*>(after_dispatch)}};
#ifdef RONMODBASE_LOAD_PROBE
    append_completion(hooks);
#endif
    return hooks;
}

void Binding::start(const RoNFixesPluginHostV1& host) {
    std::vector<mods::NativeGameplayPlugin> natives;
    RoNFixesNetworkedPluginV1 entry{};
    if (!host.networked_plugin) throw std::runtime_error("Native compatibility inventory unavailable");
    for (std::uint32_t index = 0; host.networked_plugin(host.context, index, &entry); ++index)
        natives.push_back({entry.id, entry.version, entry.path, entry.configuration ? entry.configuration : "",
                           mods::active_required_id && mods::active_required_id(host.context, entry.id)});
    state_->inspection = std::async(std::launch::async, load_content, state_->game, fs::path(host.profile), std::move(natives), inspect_binary(host.game_exe).sha256);
}

void Binding::bind_replay_lobby(ReadReplayOffer provider) {
    state_->replay_start.reset();
    state_->agreement.invalidate();
    state_->read_replay_offer = provider;
}

void Binding::bind_bhs_lobby(ReadBhsLobbyOffer provider, ConsumeBhsLobbyOffer consume) {
    if (static_cast<bool>(provider) != static_cast<bool>(consume)) throw std::invalid_argument("Incomplete BHS lobby binding");
    state_->agreement.invalidate();
    state_->read_bhs = provider;
    state_->consume_bhs = consume;
}

bool Binding::bind_bhs_transfer(ReadHostBhsBundle provider, ConsumeWireBhsBundle consume) noexcept {
    if (static_cast<bool>(provider) != static_cast<bool>(consume) || (provider && !state_->bhs_transport_ready))
        return false;
    state_->agreement.invalidate();
    state_->bhs_round = {};
    state_->read_host_bhs = provider;
    state_->consume_wire_bhs = consume;
    return true;
}

std::vector<HookRequest> Binding::bhs_transport_hooks(HMODULE net) {
    if (!net || reinterpret_cast<std::uintptr_t>(net) != state_->net) return {};
    return state_->bhs_transport.prepare(reinterpret_cast<HMODULE>(state_->rise), net, {
        state_.get(),
        [](void* context, const bhs_native::LobbyPlayers& players, std::uintptr_t peer) noexcept {
            return static_cast<State*>(context)->authorize_bhs(players, peer);
        },
        [](void* context, const bhs_native::LobbyPlayers& players, std::uintptr_t peer,
           std::span<const std::uint8_t> bytes) noexcept {
            static_cast<State*>(context)->receive_bhs(players, peer, bytes);
        }});
}

void Binding::enable_bhs_transport() noexcept { state_->bhs_transport_ready = true; }

bool Binding::consume_replay_lobby(std::string_view manifest) noexcept {
    if (state_->thread.load(std::memory_order_relaxed) != GetCurrentThreadId()) return false;
    return state_->replay_start.consume(manifest);
}

std::string_view Binding::replay_simulation(std::uintptr_t game) const noexcept {
    const auto thread = GetCurrentThreadId();
    if (state_->thread.load(std::memory_order_relaxed) != thread) return {};
    return state_->replay_simulation.read(game, thread);
}

bool Binding::read_host_authority(std::uintptr_t game, HostAuthority& role) const noexcept {
    if (!game || state_->thread.load(std::memory_order_relaxed) != GetCurrentThreadId() ||
        state_->host.game != game) return false;
    auto& host = state_->host;
    const auto system = read<std::uint32_t>(state_->rise + 0xa335c8);
    const auto is_native_system = system && read<std::uint32_t>(system) == state_->net + 0x7637c;
    const bool playing_multiplayer = read<std::int32_t>(game + 0x558) &&
        (read<std::uint8_t>(game + 0x820) & 4);
    const bool retained_owner = host.player && is_native_system && playing_multiplayer &&
        read<std::uint32_t>(system + 0x2c) == host.player && read<std::uint32_t>(system + 0x28) == host.player;
    const auto seat = host.grant.seat;
    const bool matches_slot = command_outbox::playing_owner(game, seat) >= 0 &&
        read<std::uint32_t>(game + 0xc0 + seat * 0x8c) == host.player;
    role = host.grant.observe(retained_owner, matches_slot);
    return true;
}

std::vector<HookRequest> Binding::start_hooks() const {
    // At Game::run's return, retire the simulation digest and any unused permit.
    std::vector<std::uint8_t> continuation{0x8b, 0x0d, 0, 0, 0, 0};
    const auto sync_logger = state_->rise + 0x8c4b3c;
    std::memcpy(continuation.data() + 2, &sync_logger, sizeof(sync_logger));
    // The displaced TEST/JLE consumes ESI before any lobby lock or button disable.
    return {quickmatch_notice_hook(state_->rise),
            {"fingerprint_check_before_manual_start", 0x1c5df8, {0x85, 0xf6, 0x0f, 0x8e, 0x1c, 0x01, 0, 0},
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
             HookKind::mid_hook, reinterpret_cast<void*>(before_network_game)},
            {"fingerprint_network_return", 0x187688, std::move(continuation), HookKind::mid_hook,
             reinterpret_cast<void*>(after_network_game)}};
}
}
