#include "api.hpp"
#include "core/launcher_language.hpp"
#include "features.hpp"
#include "activation.hpp"
#ifdef RONMODBASE_LOAD_PROBE
#include "load_probe.hpp"
#include "outcome.hpp"
#endif
#include "managed_plan.hpp"
#include "module.hpp"
#include "platform.hpp"
#include "plugins.hpp"
#include "game/ee2024/automatic_script_runtime.hpp"
#include "game/ee2024/path_tree_cache.hpp"
#include "workshop_plan.hpp"
#include "game/ee2024/camera_zoom.hpp"
#include "game/ee2024/caravan_search_budget.hpp"
#include "game/ee2024/unit_path_slices.hpp"
#include "game/ee2024/unit_exit_placement.hpp"
#include "game/ee2024/army_mustering.hpp"
#include "game/ee2024/ai_gather_points.hpp"
#include "game/ee2024/path_search_budget.hpp"
#include "game/ee2024/command_uid.hpp"
#include "game/ee2024/command_feedback.hpp"
#include "game/ee2024/mining_cache.hpp"
#include "game/ee2024/minimap_drag.hpp"
#include "game/ee2024/region_lookup.hpp"
#include "game/ee2024/replay_recording.hpp"
#include "game/ee2024/world_coordinates.hpp"
#include "game/ee2024/world_generation.hpp"
#include "mods/game_language.hpp"
#include "mods/installed_packages.hpp"
#include "mods/tooltip_game.hpp"
#include "hooks/context_dispatch.hpp"
#include "hooks/xml_path.hpp"
#include "mods/virtual_lobby.hpp"
#include <RoNFixes/diagnostic_log.h>
#include "hooks/city_capture.hpp"
#include "hooks/buildings.hpp"
#include "hooks/simulation.hpp"
#include "hooks/river_search.hpp"
#include <RoNFixes/buildings.h>
#include <RoNFixes/camera_zoom.h>
#include <RoNFixes/economy.h>
#include <RoNFixes/hook_groups.h>
#include <RoNFixes/mod_events.h>
#include <RoNFixes/settings_ui.h>
#include <RoNFixes/shared_fixes.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <cstring>
namespace {
std::mutex initialization_mutex;
std::atomic<bool> initialized{false};
rf::FeatureSnapshot published_features;
rf::NativePlugins* active_plugins{};
RoNFixesReadModEventV1Fn read_mod_event{};
std::uint32_t camera_zoom_level{};
std::string replay_executable_digest;

struct LiveStatus {
    std::unique_ptr<rf::activation::Channel, decltype(&UnmapViewOfFile)> channel{nullptr, &UnmapViewOfFile};
    rf::Config plan;
    rf::FeatureSnapshot actual;
    std::string inventory, renderer_history;
    bool german{rf::launcher_german()};

    bool send(bool loaded, rf::Log* log = nullptr) const {
        auto report = rf::activation::describe(plan, actual, loaded, german, inventory);
        // The game normally closes graphics just before exit. Preserve the last confirmed renderer result.
        if (!loaded && !renderer_history.empty()) report.text += renderer_history;
        if (channel && !rf::activation::publish(*channel, GetCurrentProcessId(), report))
            throw std::runtime_error("Activation report exceeds available channel capacity");
        if (log && report.warnings)
            log->write("Local feature warnings: " + std::to_string(report.warnings));
        if (log && report.blocked) log->write("Plugin startup rejected: " + report.first_failure);
        return !report.blocked;
    }
};
std::unique_ptr<LiveStatus> live_status;

// Run only after all renderer subscribers. Avoid calling unrelated plugins in a renderer hook.
void publish_renderer_status(bool loaded) noexcept {
    if (!initialized.load(std::memory_order_acquire) || !live_status) return;
    try {
        if (loaded) live_status->renderer_history.clear();
        for (const auto& [id, label] : live_status->plan.planned_labels) {
            if (!rf::activation::renderer(id)) continue;
            const auto status = active_plugins->status(id, published_features.status(id));
            live_status->actual.set(id, status);
            if (!loaded || !live_status->plan.enabled(id)) continue;
            const bool active = status == RF_FEATURE_ACTIVE || status == RF_FEATURE_ACTIVE_VIA_BUNDLE;
            const bool de = live_status->german;
            live_status->renderer_history += std::string(de ? "\r\nLetztes Grafikmodul / " : "\r\nLast renderer / ") +
                label + (active ? (de ? " [Aktiv]" : " [Active]") : (de ? " [Nicht verfügbar]" : " [Unavailable]"));
        }
        live_status->send(loaded);
    } catch (...) {
        auto& channel = *live_status->channel;
        InterlockedIncrement(&channel.sequence);
        channel.bytes = 0;
        InterlockedIncrement(&channel.sequence);
        rf::runtime_event("Renderer status unavailable");
    }
}

rf::replay_archive::Session local_replay_session() noexcept {
    return {replay_executable_digest, {}};
}

void __stdcall observe_replay_gameplay_input(RoNFixesModFileSource source, const std::uint8_t* bytes,
                                             std::uint32_t count) noexcept {
    // The automatic compiler separately captures and pins these reads in the BHS bundle.
    if (source == RF_MOD_BHS_READ && rf::automatic_script_compiler::active()) return;
    rf::replay_recording::observe_gameplay_input(source, bytes, count);
    rf::replay_playback::observe_gameplay_input(source, bytes, count);
}
struct SharedFixRequests;
thread_local SharedFixRequests* pending_fixes{};

struct SharedFixRequests {
    rf::NativePlugins& plugins;
    HMODULE image;
    std::uint32_t& level;
    bool unsigned_command_uid{};
    bool mining_nearest_geography{};
    bool clamped_region_lookup{};
    bool city_capture_spell_names{};

    SharedFixRequests(rf::NativePlugins& owner, HMODULE host, std::uint32_t& result) noexcept
        : plugins(owner), image(host), level(result) { pending_fixes = this; }
    ~SharedFixRequests() { pending_fixes = nullptr; }
    SharedFixRequests(const SharedFixRequests&) = delete;
    SharedFixRequests& operator=(const SharedFixRequests&) = delete;
};
void* __stdcall begin_context(const char* mode) noexcept {
    if (!initialized.load(std::memory_order_acquire)) return nullptr;
    return active_plugins->begin_context(mode);
}
void __stdcall end_context(void* frame, std::uint32_t completion) noexcept {
    rf::ContextDispatch::end(frame, completion);
}
#ifdef RONFIXES_TEST_HOST
DWORD WINAPI probe_destination() {
    auto* frame = begin_context("fixture");
    end_context(frame, RONMODBASE_CONTEXT_RETURNED);
    return 77;
}
bool is_fixture(HMODULE host) {
    auto marker=GetProcAddress(host,"RoNFixesFixtureMarker");
    return marker && reinterpret_cast<DWORD (WINAPI*)()>(marker)()==0x46585231;
}
#endif
}
extern "C" std::uint32_t WINAPI RoNFixesQueryFeatureV1(const char* id, std::uint32_t length) noexcept {
    if (!id || length == 0 || length > RONFIXES_FEATURE_ID_MAX_BYTES) return RF_FEATURE_INVALID_ARGUMENT;
    const std::string_view name(id, length);
    if (!rf::valid_feature_id(name)) return RF_FEATURE_INVALID_ARGUMENT;
    if (!initialized.load(std::memory_order_acquire)) return RF_FEATURE_NOT_READY;
    return active_plugins->status(name, published_features.status(name));
}

extern "C" std::uint32_t WINAPI RoNFixesRequestCameraZoomV1(std::uint32_t extra_steps) noexcept {
    if (extra_steps != 1) return RF_FEATURE_INVALID_ARGUMENT;
    constexpr std::string_view camera_feature = "farther_zoom";
    return RoNFixesQueryFeatureV1(camera_feature.data(), static_cast<std::uint32_t>(camera_feature.size()));
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestCameraZoomOutLimitV1(std::uint32_t level) noexcept {
    if (level != 2 && level != 3) return RONMODBASE_CAMERA_ZOOM_INVALID_ARGUMENT;
    if (!pending_fixes || !pending_fixes->plugins.preparing_plugin()) return RONMODBASE_CAMERA_ZOOM_NOT_READY;
    auto& request = *pending_fixes;
    if (request.level && level >= request.level) return RONMODBASE_CAMERA_ZOOM_OK;
    try {
        const auto result = request.plugins.try_queue_shared(request.image, rf::camera_zoom::plan(level),
                                                             request.level != 0);
        if (result == RONMODBASE_HOOK_GROUP_CONFLICT) return RONMODBASE_CAMERA_ZOOM_CONFLICT;
        if (result != RONMODBASE_HOOK_GROUP_OK) return RONMODBASE_CAMERA_ZOOM_REFUSED;
        request.level = level;
        return RONMODBASE_CAMERA_ZOOM_OK;
    } catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_CAMERA_ZOOM_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestSharedFixV1(std::uint32_t fix) noexcept {
    if (fix < RONMODBASE_FIX_UNSIGNED_COMMAND_UID || fix > RONMODBASE_FIX_CLAMPED_REGION_LOOKUP)
        return RONMODBASE_HOOK_GROUP_REFUSED;
    if (!pending_fixes || !pending_fixes->plugins.preparing_plugin()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    auto& request = *pending_fixes;
    try {
        const auto queue = [&](bool& queued, auto make_plans, const char* message) -> std::uint32_t {
            if (queued) return RONMODBASE_HOOK_GROUP_OK;
            auto plans = make_plans();
            const auto status = request.plugins.try_queue_shared_group(request.image, plans);
            queued = status == RONMODBASE_HOOK_GROUP_OK;
            if (queued) rf::runtime_event(message);
            return status;
        };
        switch (fix) {
        case RONMODBASE_FIX_UNSIGNED_COMMAND_UID:
            return queue(request.unsigned_command_uid, [&] {
                return rf::command_uid::plans(reinterpret_cast<std::uintptr_t>(request.image));
            }, "Shared fix planned: unsigned_command_uid");
        case RONMODBASE_FIX_MINING_NEAREST_GEOGRAPHY:
            return queue(request.mining_nearest_geography, rf::mining_cache::plans, "Shared fix planned: mining_nearest_geography");
        case RONMODBASE_FIX_CLAMPED_REGION_LOOKUP:
            return queue(request.clamped_region_lookup, [] { return std::array{rf::region_lookup::plan()}; },
                         "Shared fix planned: clamped_region_lookup");
        }
    } catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestEmbarkSearchRadiusV1(
    std::uint32_t cells, RONModBaseEmbarkSearchRadiusClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_embark_search_radius(pending_fixes->image, cells, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestEmbarkRetryV1(
    std::uint32_t frames, RONModBaseEmbarkRetryClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_embark_retry(pending_fixes->image, frames, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestUnitExitPlacementV1(
    std::uint32_t radius, RONModBaseUnitExitPlacementClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_unit_exit_placement(pending_fixes->image, radius, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestAirGarrisonRosterV1(
    std::uint32_t aircraft, RONModBaseAirGarrisonRosterClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_air_garrison_roster(pending_fixes->image, aircraft, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestGarrisonRuleV1(std::uint32_t building, std::uint32_t domain,
    std::uint32_t behavior, RONModBaseGarrisonClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_garrison_rule(pending_fixes->image, building, domain, behavior, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestBoatCollisionRuleV1(std::uint32_t type, std::uint32_t behavior,
    RONModBaseBoatCollisionClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_boat_collision_rule(pending_fixes->image, type, behavior, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestUnitSoftCollisionV1(
    std::uint32_t relationship, RONModBaseUnitSoftCollisionClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_unit_soft_collision(pending_fixes->image, relationship, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestCommerceRateCeilingV1(
    std::uint32_t ceiling, RONModBaseCommerceRateCeilingClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_commerce_rate_ceiling(pending_fixes->image, ceiling, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestAiSpyProductionRatioV1(
    std::uint32_t combat_per_spy, RONModBaseAiSpyProductionRatioClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_ai_spy_production_ratio(pending_fixes->image, combat_per_spy, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestCaravanCapacityMultiplierV1(
    std::uint32_t multiplier, RONModBaseCaravanCapacityMultiplierClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_caravan_capacity_multiplier(pending_fixes->image, multiplier, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestCityCapacityTableV1(
    const RONModBaseCityCapacityTableV1* table, RONModBaseCityCapacityClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_city_capacity_table(pending_fixes->image, table, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestAiCitySpacingV1(
    std::uint32_t per_mille, RONModBaseAiCitySpacingClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_ai_city_spacing(pending_fixes->image, per_mille, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestAiEconomyDivisorV1(
    std::uint32_t cap, RONModBaseAiEconomyDivisorClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_ai_economy_divisor(pending_fixes->image, cap, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestAiUnitPlanningV1(
    const RONModBaseAiUnitPlanningLimitsV1* limits, RONModBaseAiUnitPlanningClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_ai_unit_planning(pending_fixes->image, limits, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestAiTrainingLimitV1(
    std::uint32_t rule, std::uint32_t value, RONModBaseAiTrainingLimitClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_ai_training_limit(pending_fixes->image, rule, value, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestAiAircraftOrderFilterV1(
    std::int32_t aircraft_line, RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_ai_aircraft_order_filter(pending_fixes->image, aircraft_line, conflict); }
    catch (...) { return RONMODBASE_HOOK_GROUP_REFUSED; }
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestAiGatherPointFilterV1(
    std::int32_t building_type, RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_ai_gather_point_filter(pending_fixes->image, building_type, conflict); }
    catch (...) { return RONMODBASE_HOOK_GROUP_REFUSED; }
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestAutonomousTargetingV1(
    std::uint32_t rule, RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_autonomous_targeting(pending_fixes->image, rule, conflict); }
    catch (...) { return RONMODBASE_HOOK_GROUP_REFUSED; }
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestArmyTargetingV1(
    const RONModBaseArmyTargetingSettingsV1* settings, RONModBaseArmyTargetingClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_army_targeting(pending_fixes->image, settings, claim); }
    catch (...) { return RONMODBASE_HOOK_GROUP_REFUSED; }
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestArmyFlankingV1(
    const RONModBaseArmyFlankingSettingsV1* settings, RONModBaseArmyFlankingClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_army_flanking(pending_fixes->image, settings, claim); }
    catch (...) { return RONMODBASE_HOOK_GROUP_REFUSED; }
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestArmyAdmissionV1(
    std::uint32_t rule, RONModBaseArmyAdmissionClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_army_admission(pending_fixes->image, rule, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestTerritoryBudgetV1(
    std::uint32_t blocks, std::uint32_t* accepted) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_territory_budget(pending_fixes->image, blocks, accepted); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseSubscribeXmlPathV1(RONModBaseResolveXmlPathV1Fn resolve) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.subscribe_xml_path(pending_fixes->image, resolve); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseClaimXmlPathsV1(
    const RONModBaseXmlPathClaimV1* paths, std::uint32_t count, RONModBaseXmlPathConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!paths || !count || count > 64) return RONMODBASE_HOOK_GROUP_REFUSED;
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.claim_xml_paths(pending_fixes->image, {paths, count}, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseClaimMapAssetsV1(
    const RONModBaseXmlPathClaimV1* paths, std::uint32_t count, RONModBaseXmlPathConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!paths || !count || count > 64) return RONMODBASE_HOOK_GROUP_REFUSED;
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.claim_xml_paths(pending_fixes->image, {paths, count}, conflict, true); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseClaimMapAssetsV2(
    const RONModBaseXmlPathClaimV1* paths, std::uint32_t count, RONModBaseXmlPathConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!paths || !count || count > 64) return RONMODBASE_HOOK_GROUP_REFUSED;
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.claim_xml_paths(pending_fixes->image, {paths, count}, conflict, true, true); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseClaimMapSizeProfilesV1(const RONModBaseMapSizeProfileV1* profiles,
    std::uint32_t count, RONModBaseMapSizeProfilesConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (!profiles || !count || count > rf::map_size_profiles::style_count * rf::map_size_profiles::slot_count)
        return RONMODBASE_HOOK_GROUP_REFUSED;
    try {
        return pending_fixes->plugins.claim_map_size_profiles(pending_fixes->image, local_replay_session,
                                                              {profiles, count}, conflict);
    } catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

static std::uint32_t claim_map_size_profiles_with_xml(
    const RONModBaseMapSizeProfileV1* profiles, std::uint32_t profile_count, const RONModBaseXmlPathClaimV1* paths,
    std::uint32_t path_count, RONModBaseMapSizeXmlConflictV1* conflict, bool share_identical_content) noexcept {
    if (conflict) *conflict = {};
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (!profiles || !profile_count ||
        profile_count > rf::map_size_profiles::style_count * rf::map_size_profiles::slot_count ||
        !paths || !path_count || path_count > 64) return RONMODBASE_HOOK_GROUP_REFUSED;
    try {
        return pending_fixes->plugins.claim_map_size_profiles(pending_fixes->image, local_replay_session,
            {profiles, profile_count}, conflict ? &conflict->profiles : nullptr, {paths, path_count},
            conflict ? &conflict->paths : nullptr, share_identical_content);
    } catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseClaimMapSizeProfilesWithXmlV1(
    const RONModBaseMapSizeProfileV1* profiles, std::uint32_t profile_count, const RONModBaseXmlPathClaimV1* paths,
    std::uint32_t path_count, RONModBaseMapSizeXmlConflictV1* conflict) noexcept {
    return claim_map_size_profiles_with_xml(profiles, profile_count, paths, path_count, conflict, false);
}

extern "C" std::uint32_t WINAPI RoNModBaseClaimMapSizeProfilesWithXmlV2(
    const RONModBaseMapSizeProfileV1* profiles, std::uint32_t profile_count, const RONModBaseXmlPathClaimV1* paths,
    std::uint32_t path_count, RONModBaseMapSizeXmlConflictV1* conflict) noexcept {
    return claim_map_size_profiles_with_xml(profiles, profile_count, paths, path_count, conflict, true);
}

extern "C" std::uint32_t WINAPI RoNModBaseSetMapSizeProfileLabelV1(std::uint32_t style, std::uint32_t slot,
    const wchar_t* label, RONModBaseMapSizeProfilesConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (!label) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto length = wcsnlen(label, rf::map_size_profiles::map_size_label_limit + 1);
    try { return pending_fixes->plugins.set_map_size_profile_label(style, slot, {label, length}, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseClaimMapStyleLabelV1(std::uint32_t id,
    const wchar_t* key, const wchar_t* label, RONModBaseMapStyleLabelConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.claim_map_style_label(pending_fixes->image, id, key, label, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseClaimCategoryLabelsV1(const RONModBaseCategoryLabelV1* labels,
    std::uint32_t count, RONModBaseCategoryLabelConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (!labels || !count || count > 29) return RONMODBASE_HOOK_GROUP_REFUSED;
    try { return pending_fixes->plugins.claim_category_labels(pending_fixes->image, {labels, count}, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRegisterReplayCommandV1(
    const RONModBaseReplayCommandV1* command, RONModBaseReplayCommandConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!pending_fixes) return RONMODBASE_REPLAY_COMMAND_UNAVAILABLE;
    try {
        return pending_fixes->plugins.register_replay_command(pending_fixes->image, local_replay_session, command, conflict);
    } catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_REPLAY_COMMAND_UNAVAILABLE;
}

extern "C" std::uint32_t WINAPI RoNModBaseRegisterSimulationCommandV1(
    const RONModBaseSimulationCommandV1* command, RONModBaseReplayCommandConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!pending_fixes) return RONMODBASE_REPLAY_COMMAND_UNAVAILABLE;
    try {
        return pending_fixes->plugins.register_simulation_command(pending_fixes->image, local_replay_session, command, conflict);
    } catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_REPLAY_COMMAND_UNAVAILABLE;
}

extern "C" std::uint32_t WINAPI RoNModBaseClaimSimulationCommandSenderV1(std::uint32_t kind,
    std::uint32_t version, RONModBaseSimulationCommandSenderV1* sender, RONModBaseReplayCommandConflictV1* conflict) noexcept {
    if (sender) *sender = {};
    if (conflict) *conflict = {};
    if (!pending_fixes) return RONMODBASE_REPLAY_COMMAND_UNAVAILABLE;
    try {
        return pending_fixes->plugins.claim_simulation_command_sender(pending_fixes->image, kind, version, sender, conflict);
    } catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_REPLAY_COMMAND_UNAVAILABLE;
}

extern "C" std::uint32_t WINAPI RoNModBaseRegisterTooltipValueV1(
    const RONModBaseTooltipValueRegistrationV1* registration, RONModBaseTooltipValueResultV1* result) noexcept {
    if (result) *result = {};
    if (!pending_fixes) return RONMODBASE_TOOLTIP_VALUE_UNAVAILABLE;
    try { return pending_fixes->plugins.register_tooltip_value(registration, result); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_TOOLTIP_VALUE_UNAVAILABLE;
}

extern "C" std::uint32_t WINAPI RoNModBaseSubscribeCityCaptureV1(
    const RONModBaseCityCaptureSubscriberV1* subscription) noexcept {
    if (!subscription) return RONMODBASE_HOOK_GROUP_REFUSED;
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.subscribe_city_capture(pending_fixes->image, *subscription); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseSubscribeAssimilationUpgradeV1(
    RONModBaseCheckAssimilationUpgradeV1Fn callback, RONModBaseHookConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.subscribe_assimilation_upgrade(pending_fixes->image, callback, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseSubscribeCityCaptureRefusalV1(
    RONModBaseOnCityCaptureRefusedV1Fn callback) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.subscribe_city_capture_refusal(callback); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestCityCaptureSpellNamesV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!pending_fixes || !pending_fixes->plugins.preparing_plugin()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    auto& request = *pending_fixes;
    if (request.city_capture_spell_names) return RONMODBASE_HOOK_GROUP_OK;
    try {
        auto plans = rf::city_capture_spell_name_plans(reinterpret_cast<std::uintptr_t>(request.image));
        const auto result = request.plugins.try_queue_shared_group(request.image, plans, conflict);
        request.city_capture_spell_names = result == RONMODBASE_HOOK_GROUP_OK;
        return result;
    } catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseQueryBuildingRoomV1(std::int32_t player) noexcept {
#ifdef RONFIXES_TEST_HOST
    static_cast<void>(player);
    return RONMODBASE_BUILDING_ROOM_UNKNOWN;
#else
    if (!initialized.load(std::memory_order_acquire)) return RONMODBASE_BUILDING_ROOM_UNKNOWN;
    return rf::building_room(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)), player);
#endif
}

extern "C" std::uint32_t WINAPI RoNModBaseSubscribeBuildingCompletedV1(RONModBaseOnBuildingCompletedV1Fn completed) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.subscribe_building_completed(pending_fixes->image, completed); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseSubscribePlacementCheckV1(
    std::uint32_t source, RONModBaseOnPlacementCheckV1Fn callback, RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.subscribe_placement_check(pending_fixes->image, source, callback, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseSubscribeUnitTrainingV1(
    RONModBaseOnUnitTrainingV1Fn callback, RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.subscribe_unit_training(pending_fixes->image, callback, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseSubscribeConstructionDiagnosticV1(
    RONModBaseOnConstructionDiagnosticV1Fn callback, RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.subscribe_construction_diagnostic(pending_fixes->image, callback, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseSubscribeConstructionCheckV1(
    const RONModBaseConstructionSubscriberV1* subscription) noexcept {
    if (!subscription) return RONMODBASE_HOOK_GROUP_REFUSED;
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.subscribe_construction_check(pending_fixes->image, *subscription); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseSubscribeConstructionWorkV1(
    const RONModBaseConstructionWorkSubscriberV1* subscription) noexcept {
    if (!subscription) return RONMODBASE_HOOK_GROUP_REFUSED;
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.subscribe_construction_work(pending_fixes->image, *subscription); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::int32_t WINAPI RoNModBaseQueryBuildingCityV1(
    std::int32_t owner, std::int32_t object_slot, std::uint32_t object_uid) noexcept {
#ifdef RONFIXES_TEST_HOST
    static_cast<void>(owner);
    static_cast<void>(object_slot);
    static_cast<void>(object_uid);
    return -1;
#else
    if (!initialized.load(std::memory_order_acquire)) return -1;
    return rf::building_city(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)), owner, object_slot, object_uid);
#endif
}

extern "C" std::uint32_t WINAPI RoNModBaseSubscribeEconomyV1(
    const RONModBaseEconomySubscriberV1* subscription) noexcept {
    if (!subscription) return RONMODBASE_HOOK_GROUP_REFUSED;
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.subscribe_economy(pending_fixes->image, *subscription); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestSoloChecksumShortcutV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_solo_checksum_shortcut(pending_fixes->image, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseSubscribeCommandPackagesV1(
    const RONModBaseCommandPackageSubscriberV1* subscription, RONModBaseHookConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!subscription) return RONMODBASE_HOOK_GROUP_REFUSED;
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.subscribe_command_packages(pending_fixes->image, *subscription, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestSentGroupCacheV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_sent_group_cache(pending_fixes->image, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestHostVirtualAddressSpaceV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_host_virtual_address_space(pending_fixes->image, local_replay_session, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseReadHostVirtualAddressSpaceV1(
    RONModBaseHostVirtualAddressSpaceV1* sample) noexcept {
    return rf::host_commands::read_host_virtual_address_space(sample);
}

extern "C" std::uint32_t WINAPI RoNModBaseSubscribeSimulationFrameV1(RONModBaseOnSimulationFrameV1Fn callback) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.subscribe_simulation_frame(pending_fixes->image, callback); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseSubscribeSimulationRulesV1(const RONModBaseSimulationRulesV1* rules,
    RONModBaseHookConflictV1* conflict) noexcept {
    if (!rules) return RONMODBASE_HOOK_GROUP_REFUSED;
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.subscribe_simulation_rules(pending_fixes->image, *rules, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseSubscribeNamedSimulationStateV1(const char* name,
    std::uint32_t name_length, const RONModBaseSimulationStateV1* state, RONModBaseHookConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!state || !name || !name_length || name_length > 63) return RONMODBASE_HOOK_GROUP_REFUSED;
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    const RONModBaseSimulationRulesV1 rules{sizeof(rules), nullptr, nullptr, nullptr, state};
    try {
        return pending_fixes->plugins.subscribe_simulation_rules(pending_fixes->image, rules, conflict, {name, name_length});
    } catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseQueueSimulationMessageV1(
    std::int32_t player, const char* message, std::uint32_t length) noexcept {
    return rf::SimulationDispatch::queue_message(player, message, length);
}

extern "C" std::uint32_t WINAPI RoNModBaseQueueSimulationPingV1(
    std::int32_t player, std::int32_t color_player, std::int32_t x, std::int32_t y) noexcept {
    return rf::SimulationDispatch::queue_ping(player, color_player, x, y);
}

extern "C" std::uint32_t WINAPI RoNModBaseQueueLocalColoredMinimapPingV1(
    std::int32_t player, std::uint32_t rgb, std::int32_t x, std::int32_t y) noexcept {
    return rf::SimulationDispatch::queue_colored_ping(player, rgb, x, y);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadTerritorySnapshotV1(RONModBaseTerritoryCellV1* cells,
    std::uint32_t cell_capacity, std::uint32_t* cell_count, RONModBaseTerritoryCityV1* cities,
    std::uint32_t city_capacity, std::uint32_t* city_count) noexcept {
    return rf::SimulationDispatch::read_territory(cells, cell_capacity, cell_count, cities, city_capacity, city_count);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadSimulationUnitsV1(std::uint32_t flags,
    RONModBaseSimulationUnitV1* units, std::uint32_t capacity, std::uint32_t* count) noexcept {
    return rf::SimulationDispatch::read_units(flags, units, capacity, count);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadGarrisonV1(std::int32_t owner, std::int32_t slot, std::uint32_t uid,
    RONModBaseGarrisonOccupantV1* occupants, std::uint32_t capacity, std::uint32_t* count) noexcept {
    return rf::SimulationDispatch::read_garrison(owner, slot, uid, occupants, capacity, count);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadBuildingGarrisonRoomV1(std::int32_t owner, std::int32_t slot,
    std::uint32_t uid, RONModBaseBuildingGarrisonRoomV1* room) noexcept {
    return rf::SimulationDispatch::read_building_garrison_room(owner, slot, uid, room);
}

extern "C" std::uint32_t WINAPI RoNModBaseCheckBuildingGarrisonV1(const RONModBaseGarrisonObjectV1* unit,
    const RONModBaseGarrisonObjectV1* building, std::uint32_t* incoming_cost) noexcept {
    return rf::SimulationDispatch::check_building_garrison(unit, building, incoming_cost);
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestObjectCapacityV1(
    const RONModBaseObjectCapacityProfileV1* profile, RONModBaseObjectCapacityClaimV1* claim) noexcept {
    if (claim) *claim = {};
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try {
        return pending_fixes->plugins.request_object_capacity(pending_fixes->image, local_replay_session, profile, claim);
    } catch (...) { return RONMODBASE_HOOK_GROUP_REFUSED; }
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestObjectLifetimesV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_object_lifetimes(pending_fixes->image, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
}

extern "C" std::int32_t WINAPI RoNModBaseReadSimulationPlayerOwnerV1(std::int32_t seat) noexcept {
    return rf::SimulationDispatch::read_player_owner(seat);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadBuildingLocationV1(const RONModBaseGarrisonObjectV1* building,
    RONModBaseWorldPointV1* point) noexcept {
    return rf::SimulationDispatch::read_building_location(building, point);
}

extern "C" std::uint64_t WINAPI RoNModBaseReadBuildingGenerationV1(const RONModBaseGarrisonObjectV1* building,
    std::int32_t type_index) noexcept {
    return rf::SimulationDispatch::read_building_generation(building, type_index);
}

extern "C" std::uint32_t WINAPI RoNModBaseMatchResidentUnitTypeV1(const RONModBaseGarrisonObjectV1* unit,
    std::int32_t family, std::uint32_t* matched) noexcept {
    return rf::SimulationDispatch::match_resident_unit_type(unit, family, matched);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadSimulationPlayersV1(
    RONModBaseSimulationPlayersV1* players) noexcept {
    return rf::SimulationDispatch::read_simulation_players(players);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadResidentUnitLocationV1(const RONModBaseGarrisonObjectV1* unit,
    RONModBaseResidentUnitLocationV1* location) noexcept {
    return rf::SimulationDispatch::read_resident_unit_location(unit, location);
}

extern "C" std::uint32_t WINAPI RoNModBaseCountResidentUnitsV1(std::int32_t owner, std::int32_t domain,
    std::uint32_t role_mask, std::uint32_t* count) noexcept {
    return rf::SimulationDispatch::count_resident_units(owner, domain, role_mask, count);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadAiUnitTrainingV1(std::int32_t owner, std::int32_t family,
    RONModBaseAiUnitTrainingV1* training) noexcept {
    return rf::SimulationDispatch::read_ai_unit_training(owner, family, training);
}

extern "C" std::uint32_t WINAPI RoNModBaseQueueAiUnitTrainingV1(
    const RONModBaseGarrisonObjectV1* trainer, std::int32_t type_index) noexcept {
    return rf::SimulationDispatch::queue_ai_unit_training(trainer, type_index);
}

extern "C" std::uint32_t WINAPI RoNModBaseDetachAiLandArmySquadV1(
    const RONModBaseGarrisonObjectV1* captain, std::uint32_t flags) noexcept {
    return rf::SimulationDispatch::detach_ai_land_army_squad(captain, flags);
}

extern "C" std::uint32_t WINAPI RoNModBaseRaiseAiAirWeightV1(std::int32_t owner, std::int32_t minimum) noexcept {
    return rf::SimulationDispatch::raise_ai_air_weight(owner, minimum);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadResidentUnitsV1(std::int32_t owner, std::int32_t domain,
    RONModBaseGarrisonOccupantV1* units, std::uint32_t capacity, std::uint32_t* count) noexcept {
    return rf::SimulationDispatch::read_resident_units(owner, domain, units, capacity, count);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadSimulationBuildingsV2(
    std::int32_t owner, std::int32_t type_index, std::uint32_t flags,
    RONModBaseSimulationBuildingV1* buildings, std::uint32_t capacity, std::uint32_t* count) noexcept {
    return rf::SimulationDispatch::read_simulation_buildings_v2(owner, type_index, flags, buildings, capacity, count);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadPlayerEconomySnapshotV1(
    std::int32_t owner, RONModBasePlayerEconomyV1* economy, RONModBaseCityEconomyV1* cities,
    std::uint32_t capacity, std::uint32_t* count) noexcept {
    return rf::SimulationDispatch::read_player_economy_snapshot(owner, economy, cities, capacity, count);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadBuildingWorkforceV2(
    const RONModBaseGarrisonObjectV1* building, RONModBaseBuildingWorkforceV2* workforce) noexcept {
    return rf::SimulationDispatch::read_building_workforce_v2(building, workforce);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadBuildingWorkforceV1(
    const RONModBaseGarrisonObjectV1* building, RONModBaseBuildingWorkforceV1* workforce) noexcept {
    return rf::SimulationDispatch::read_building_workforce(building, workforce);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadPlayerArmySnapshotV1(
    std::int32_t owner, std::int32_t domain, std::uint32_t role_mask,
    RONModBaseSimulationArmyV1* armies, std::uint32_t army_capacity, std::uint32_t* army_count,
    RONModBaseSimulationArmyMemberV1* members, std::uint32_t member_capacity, std::uint32_t* member_count) noexcept {
    return rf::SimulationDispatch::read_player_army_snapshot(owner, domain, role_mask,
        armies, army_capacity, army_count, members, member_capacity, member_count);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadFilteredSimulationUnitsV1(std::int32_t owner,
    std::int32_t domain, std::uint32_t role_mask, RONModBaseSimulationUnitV1* units,
    std::uint32_t capacity, std::uint32_t* count) noexcept {
    return rf::SimulationDispatch::read_filtered_units(owner, domain, role_mask, units, capacity, count);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadSimulationBuildingsV1(std::int32_t owner, std::int32_t type_index,
    RONModBaseSimulationBuildingV1* buildings, std::uint32_t capacity, std::uint32_t* count) noexcept {
    return rf::SimulationDispatch::read_simulation_buildings(owner, type_index, buildings, capacity, count);
}

extern "C" std::uint32_t WINAPI RoNModBaseProduceAiCityBuildingV1(const RONModBaseGarrisonObjectV1* center,
    std::int32_t city_slot, std::int32_t building_type) noexcept {
    return rf::SimulationDispatch::produce_ai_city_building(center, city_slot, building_type);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadCityBuildingsV1(std::int32_t owner, std::int32_t city_slot,
    RONModBaseCityBuildingsHeaderV1* city, RONModBaseCityBuildingV1* buildings,
    std::uint32_t capacity, std::uint32_t* count) noexcept {
    return rf::SimulationDispatch::read_city_buildings(owner, city_slot, city, buildings, capacity, count);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadUnitGarrisonBuildingV1(
    const RONModBaseGarrisonObjectV1* unit, RONModBaseUnitGarrisonBuildingV1* building) noexcept {
    return rf::SimulationDispatch::read_unit_garrison_building(unit, building);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadAircraftFlightV1(
    const RONModBaseGarrisonObjectV1* aircraft, RONModBaseAircraftFlightV1* flight) noexcept {
    return rf::SimulationDispatch::read_aircraft_flight(aircraft, flight);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadAircraftFuelV1(
    const RONModBaseGarrisonObjectV1* aircraft, RONModBaseAircraftFuelV1* fuel) noexcept {
    return rf::SimulationDispatch::read_aircraft_fuel(aircraft, fuel);
}

extern "C" std::uint32_t WINAPI RoNModBaseStartBasedAircraftPatrolV1(const RONModBaseGarrisonObjectV1* aircraft,
    const RONModBaseGarrisonObjectV1* source, std::int32_t x, std::int32_t y) noexcept {
    return rf::SimulationDispatch::start_based_aircraft_patrol(aircraft, source, x, y);
}

extern "C" std::uint32_t WINAPI RoNModBaseStartBasedAircraftPatrolV2(const RONModBaseGarrisonObjectV1* aircraft,
    const RONModBaseGarrisonObjectV1* source, std::int32_t x, std::int32_t y, std::uint32_t anchor) noexcept {
    return rf::SimulationDispatch::start_based_aircraft_patrol_v2(aircraft, source, x, y, anchor);
}

extern "C" std::uint32_t WINAPI RoNModBaseCountResidentUnitFamiliesV1(std::int32_t owner, std::int32_t domain,
    std::uint32_t role_mask, const std::int32_t* families, std::uint32_t family_count, std::uint32_t* counts,
    std::uint32_t* total) noexcept {
    return rf::SimulationDispatch::count_resident_unit_families(owner, domain, role_mask, families, family_count,
        counts, total);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadAiUnitTrainingV3(std::int32_t owner, std::int32_t family,
    RONModBaseAiUnitTrainingV3* training) noexcept {
    return rf::SimulationDispatch::read_ai_unit_training_v3(owner, family, training);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadAiGatherPointDiagnosticsV1(std::int32_t owner,
    std::int32_t building_type, RONModBaseAiGatherPointDiagnosticsV1* output, std::uint32_t size) noexcept {
    return rf::ai_gather_points::read_diagnostics(owner, building_type, output, size);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadAiUnitTrainingV2(std::int32_t owner, std::int32_t family,
    RONModBaseAiUnitTrainingV2* training) noexcept {
    return rf::SimulationDispatch::read_ai_unit_training_v2(owner, family, training);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadPlayerUnitBudgetV1(std::int32_t owner,
    RONModBasePlayerUnitBudgetV1* budget) noexcept {
    return rf::SimulationDispatch::read_player_unit_budget(owner, budget);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadAiTrainersV1(std::int32_t owner, std::int32_t family,
    RONModBaseAiTrainerV1* trainers, std::uint32_t capacity, std::uint32_t* count) noexcept {
    return rf::SimulationDispatch::read_ai_trainers(owner, family, trainers, capacity, count);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadAiPopulationV1(std::int32_t owner,
    RONModBaseAiPopulationV1* population) noexcept {
    return rf::SimulationDispatch::read_ai_population(owner, population);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadSimulationCityCentersV1(
    RONModBaseSimulationCityCenterV1* cities, std::uint32_t capacity, std::uint32_t* count) noexcept {
    return rf::SimulationDispatch::read_simulation_city_centers(cities, capacity, count);
}

extern "C" std::uint32_t WINAPI RoNModBaseStartIdleBasedAircraftPatrolV1(
    const RONModBaseGarrisonObjectV1* aircraft, const RONModBaseGarrisonObjectV1* source,
    std::int32_t x, std::int32_t y, std::uint32_t anchor) noexcept {
    return rf::SimulationDispatch::start_idle_based_aircraft_patrol(aircraft, source, x, y, anchor);
}

extern "C" std::uint32_t WINAPI RoNModBaseReplaceAirborneAircraftOrderV1(
    const RONModBaseGarrisonObjectV1* aircraft, const RONModBaseAirborneAircraftOrderV1* order) noexcept {
    return rf::SimulationDispatch::replace_airborne_aircraft_order(aircraft, order);
}

extern "C" std::uint32_t WINAPI RoNModBaseResumeAircraftTransferV1(const RONModBaseGarrisonObjectV1* aircraft,
    const RONModBaseGarrisonObjectV1* source, const RONModBaseGarrisonObjectV1* transfer_destination) noexcept {
    return rf::SimulationDispatch::resume_aircraft_transfer(aircraft, source, transfer_destination);
}

extern "C" std::uint32_t WINAPI RoNModBaseRedirectAircraftTransferV1(const RONModBaseGarrisonObjectV1* aircraft,
    const RONModBaseGarrisonObjectV1* source, const RONModBaseGarrisonObjectV1* transfer_destination,
    std::int32_t x, std::int32_t y) noexcept {
    return rf::SimulationDispatch::redirect_aircraft_transfer(aircraft, source, transfer_destination, x, y);
}

extern "C" std::uint32_t WINAPI RoNModBaseReplaceMatchingAircraftPatrolV1(const RONModBaseGarrisonObjectV1* aircraft,
    const RONModBaseGarrisonObjectV1* source, std::int32_t expected_x, std::int32_t expected_y,
    const RONModBaseAirborneAircraftOrderV1* replacement) noexcept {
    return rf::SimulationDispatch::replace_matching_aircraft_patrol(aircraft, source, expected_x, expected_y,
        replacement);
}

extern "C" std::uint32_t WINAPI RoNModBaseReturnIdleAircraftV1(
    const RONModBaseGarrisonObjectV1* aircraft, const RONModBaseGarrisonObjectV1* home) noexcept {
    return rf::SimulationDispatch::return_idle_aircraft(aircraft, home);
}

extern "C" std::uint32_t WINAPI RoNModBaseClearBuildingGatherRouteV1(
    const RONModBaseGarrisonObjectV1* building) noexcept {
    return rf::SimulationDispatch::clear_building_gather_route(building);
}

extern "C" std::uint32_t WINAPI RoNModBaseClearBuildingGatherRouteV2(const RONModBaseGarrisonObjectV1* building,
    const RONModBaseGarrisonObjectV1* reserved, std::uint32_t reserved_count) noexcept {
    return rf::SimulationDispatch::recover_building_gather_route(building, reserved, reserved_count);
}

extern "C" std::uint32_t WINAPI RoNModBaseCancelParkedAircraftOrderV1(
    const RONModBaseGarrisonObjectV1* aircraft, const RONModBaseAirborneAircraftOrderV1* expected) noexcept {
    return rf::SimulationDispatch::cancel_parked_aircraft_order(aircraft, expected);
}

extern "C" std::uint32_t WINAPI RoNModBaseStartBasedAircraftAttackV1(const RONModBaseGarrisonObjectV1* aircraft,
    const RONModBaseGarrisonObjectV1* source, const RONModBaseGarrisonObjectV1* target) noexcept {
    return rf::SimulationDispatch::start_based_aircraft_attack(aircraft, source, target);
}

extern "C" std::uint32_t WINAPI RoNModBaseStartBasedAircraftTransferV1(const RONModBaseGarrisonObjectV1* aircraft,
    const RONModBaseGarrisonObjectV1* source, const RONModBaseGarrisonObjectV1* destination) noexcept {
    return rf::SimulationDispatch::start_based_aircraft_transfer(aircraft, source, destination);
}

extern "C" std::uint32_t WINAPI RoNModBaseStartIdleBasedAircraftTransferV1(const RONModBaseGarrisonObjectV1* aircraft,
    const RONModBaseGarrisonObjectV1* source, const RONModBaseGarrisonObjectV1* destination) noexcept {
    return rf::SimulationDispatch::start_idle_based_aircraft_transfer(aircraft, source, destination);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadGroundGarrisonSquadV1(const RONModBaseGarrisonObjectV1* captain,
    const RONModBaseGarrisonObjectV1* source, RONModBaseGarrisonObjectV1* members,
    std::uint32_t capacity, std::uint32_t* count) noexcept {
    return rf::SimulationDispatch::read_ground_garrison_squad(captain, source, members, capacity, count);
}

extern "C" std::uint32_t WINAPI RoNModBaseMoveGroundGarrisonSquadV1(const RONModBaseGarrisonObjectV1* captain,
    const RONModBaseGarrisonObjectV1* source, const RONModBaseGarrisonObjectV1* destination,
    std::uint32_t* moved_count) noexcept {
    return rf::SimulationDispatch::move_ground_garrison_squad(captain, source, destination, moved_count);
}

extern "C" std::uint32_t WINAPI RoNModBaseUnloadGroundGarrisonSquadV1(const RONModBaseGarrisonObjectV1* captain,
    const RONModBaseGarrisonObjectV1* source, const RONModBaseGarrisonObjectV1* anchor,
    std::int32_t x, std::int32_t y, RONModBaseGroundGarrisonUnloadV1* report) noexcept {
    return rf::SimulationDispatch::unload_ground_garrison_squad(captain, source, anchor, x, y, report);
}

extern "C" std::uint32_t WINAPI RoNModBaseExitGroundGarrisonSquadV1(const RONModBaseGarrisonObjectV1* captain,
    const RONModBaseGarrisonObjectV1* source, std::uint32_t* exited) noexcept {
    return rf::SimulationDispatch::exit_ground_garrison_squad(captain, source, exited);
}

extern "C" std::uint32_t WINAPI RoNModBaseWriteDiagnosticRecordV1(
    const char* channel, std::uint32_t channel_length, const char* payload, std::uint32_t payload_length) noexcept {
    if (!channel || !channel_length || channel_length > 48 || !payload || !payload_length || payload_length > 1024)
        return 0;
    const std::string_view name(channel, channel_length), data(payload, payload_length);
    if (!std::ranges::all_of(name, [](char c) {
            return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                c == '.' || c == '_' || c == '-';
        }) || !std::ranges::all_of(data, [](char c) { return c >= ' ' && c <= '~'; })) return 0;
    try {
        std::string line = "MODDIAG ";
        line.append(name);
        line.push_back(' ');
        line.append(data);
        rf::runtime_event(line);
        return 1;
    } catch (...) {
        return 0;
    }
}

extern "C" std::uint32_t WINAPI RoNModBaseReadRegionClampDiagnosticsV1(
    RONModBaseRegionClampDiagnosticsV1* snapshot, std::uint32_t size) noexcept {
    if (!snapshot || size != sizeof(*snapshot)) return 0;
    rf::region_lookup::read_diagnostics(*snapshot);
    return 1;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestPathTreeCacheV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_path_tree_cache(pending_fixes->image, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseReadPathTreeCacheStatsV2(RONModBasePathTreeCacheStatsV2* stats) noexcept {
    return stats && rf::PathTreeCache::read_stats(*stats);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadPathTreeCacheStatsV1(RONModBasePathTreeCacheStatsV1* stats) noexcept {
    if (!stats || !initialized.load(std::memory_order_acquire)) return 0;
    return rf::PathTreeCache::read_stats(*stats);
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestPathSearchBudgetV1(std::uint32_t block, std::uint32_t tile,
                                                                    RONModBasePathSearchBudgetClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_path_search_budget(pending_fixes->image, block, tile, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestCaravanSearchResumesV1(std::uint32_t attempts,
    std::uint32_t capacity, std::uint32_t idle, RONModBaseCaravanSearchResumesClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try {
        return pending_fixes->plugins.request_caravan_search_resumes(pending_fixes->image, attempts, capacity, idle, claim);
    } catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseReadCaravanSearchDiagnosticsV1(
    RONModBaseCaravanSearchDiagnosticsV1* out, std::uint32_t size) noexcept {
    return out && size == sizeof(*out) && rf::caravan_search_budget::read_diagnostics(*out);
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestCaravanSearchBudgetV1(std::uint32_t allowance,
    std::uint32_t minimum, RONModBaseCaravanSearchBudgetClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_caravan_search_budget(pending_fixes->image, allowance, minimum, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseReadRouteSearchDiagnosticsV1(
    RONModBaseRouteSearchDiagnosticsV1* out, std::uint32_t size) noexcept {
    return out && size == sizeof(*out) && rf::path_search_budget::read_diagnostics(*out);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadUnitPathSliceDiagnosticsV1(
    RONModBaseUnitPathSliceDiagnosticsV1* out, std::uint32_t size) noexcept {
    return out && size == sizeof(*out) && rf::unit_path_slices::read_diagnostics(*out);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadUnitExitPlacementDiagnosticsV1(
    RONModBaseUnitExitPlacementDiagnosticsV1* out, std::uint32_t size) noexcept {
    return out && size == sizeof(*out) && rf::unit_exit_placement::read_diagnostics(*out);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadArmyMusteringDiagnosticsV1(
    RONModBaseArmyMusteringDiagnosticsV1* out, std::uint32_t size) noexcept {
    return out && size == sizeof(*out) && rf::army_mustering::read_diagnostics(*out);
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestArmyMusteringV1(std::uint32_t divisor,
    std::uint32_t maximum, RONModBaseArmyMusteringClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_army_mustering(pending_fixes->image, divisor, maximum, claim); }
    catch (...) { return RONMODBASE_HOOK_GROUP_REFUSED; }
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestUnitPathSlicesV1(std::uint32_t allowance,
    RONModBaseUnitPathSlicesClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_unit_path_slices(pending_fixes->image, allowance, claim); }
    catch (...) { return RONMODBASE_HOOK_GROUP_REFUSED; }
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestPathSearchQuotaV1(std::uint32_t multiplier, std::uint32_t grants,
    RONModBasePathSearchQuotaClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_path_search_quota(pending_fixes->image, multiplier, grants, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestRiverSearchBudgetV1(std::uint32_t budget,
    RONModBaseRiverSearchClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_river_search_budget(pending_fixes->image, budget, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestStockScenarioExportV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_stock_scenario_export(pending_fixes->image, conflict); }
    catch (...) { return RONMODBASE_HOOK_GROUP_REFUSED; }
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestUnitSlotNotificationsV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_unit_slot_notifications(pending_fixes->image, conflict); }
    catch (...) { return RONMODBASE_HOOK_GROUP_REFUSED; }
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestUnitSlotRoomV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_unit_slot_room(pending_fixes->image, conflict); }
    catch (...) { return RONMODBASE_HOOK_GROUP_REFUSED; }
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestWorldCoordinateCapacityV1(std::uint32_t minimum_entries_per_side,
    RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try {
        return pending_fixes->plugins.request_world_coordinate_capacity(pending_fixes->image,
                                                                       minimum_entries_per_side, conflict);
    } catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseReadWorldCoordinateCapacityV1() noexcept {
    if (!initialized.load(std::memory_order_acquire)) return 0;
    return rf::world_coordinates::live_capacity(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
}

extern "C" std::uint32_t WINAPI RoNModBaseReadRiverSearchStatsV1(RONModBaseRiverSearchStatsV1* stats) noexcept {
    if (!stats || stats->size != sizeof(*stats)) return 0;
    return rf::RiverSearch::read_stats(*stats);
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestWideRegionCandidatesV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_wide_region_candidates(pending_fixes->image, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestWeightedRegionChoiceV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_weighted_region_choice(pending_fixes->image, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestIntegerRandomMappingV1(std::uint32_t mapping,
    RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_integer_random_mapping(pending_fixes->image, mapping, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestTerritoryBorderWidthV1(float multiplier,
    RONModBaseTerritoryBorderWidthClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_territory_border_width(pending_fixes->image, multiplier, claim); }
    catch (...) { return RONMODBASE_HOOK_GROUP_REFUSED; }
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestTerritoryBorderOpacityV1(std::uint32_t opacity,
    RONModBaseTerritoryBorderOpacityClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_territory_border_opacity(pending_fixes->image, opacity, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestWideBorderCleanupV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_wide_border_cleanup(pending_fixes->image, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestWideBorderCacheV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_wide_border_cache(pending_fixes->image, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestWideBorderMorphV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_wide_border_morph(pending_fixes->image, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestWideBorderGeometryV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_wide_border_geometry(pending_fixes->image, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestLocalColoredPingsV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_local_colored_pings(pending_fixes->image, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseReplaceLocalColoredPingsV1(
    const RONModBaseLocalColoredPingV1* points, std::uint32_t count) noexcept {
    return rf::SimulationDispatch::replace_local_colored_pings(points, count);
}

extern "C" std::uint32_t WINAPI RoNModBaseRegisterLocalHudTickV1(
    const RONModBaseLocalHudListenerV1* listener, RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.register_local_hud_tick(pending_fixes->image, listener, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseReadLocalMapViewV1(
    RONModBaseLocalMapViewV1* view, std::uint32_t size) noexcept {
    return rf::minimap_drag::read_local_view(view, size);
}

extern "C" std::uint32_t WINAPI RoNModBaseFocusLocalMapViewV1(
    std::uint64_t revision, std::int32_t x, std::int32_t y) noexcept {
    return rf::minimap_drag::focus_local_view(revision, x, y);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadLocalMapFogV1(
    std::uint64_t revision, const RONModBaseFogRectV1* rect, std::uint8_t* levels, std::uint32_t capacity) noexcept {
    return rf::minimap_drag::read_local_fog(revision, rect, levels, capacity);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadLocalMapTerrainV1(
    std::uint64_t revision, const RONModBaseMapRectV1* rect, RONModBaseLocalMapCellV1* cells,
    std::uint32_t capacity) noexcept {
    return rf::minimap_drag::read_local_terrain(revision, rect, cells, capacity);
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestMinimapDragCenterV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_minimap_drag_center(pending_fixes->image, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRegisterNativeGroupOrderCaptureV1(
    const RONModBaseNativeGroupCaptureListenerV1* listener, RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.register_native_group_order_capture(pending_fixes->image, listener, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRegisterNativeGroupOrderTurnV1(
    const RONModBaseNativeGroupOrderListenerV1* listener, RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.register_native_group_order_turn(pending_fixes->image, listener, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestNamedSelectionSpellsV1(RONModBaseReplayCommandConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_REPLAY_COMMAND_UNAVAILABLE;
    try { return pending_fixes->plugins.request_named_selection_spells(pending_fixes->image, local_replay_session, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_REPLAY_COMMAND_UNAVAILABLE;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestNamedSelectionAreaSpellV1(RONModBaseReplayCommandConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_REPLAY_COMMAND_UNAVAILABLE;
    try { return pending_fixes->plugins.request_named_selection_area_spell(pending_fixes->image, local_replay_session, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_REPLAY_COMMAND_UNAVAILABLE;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestSelectionGroupSpellsV1(RONModBaseReplayCommandConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_REPLAY_COMMAND_UNAVAILABLE;
    try { return pending_fixes->plugins.request_selection_group_spells(pending_fixes->image, local_replay_session, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_REPLAY_COMMAND_UNAVAILABLE;
}

extern "C" std::uint32_t WINAPI RoNModBaseReadForwardedOrderFeedbackV1(
    RONModBaseForwardedOrderFeedbackV1* snapshot, std::uint32_t size) noexcept {
    return snapshot && size == sizeof(*snapshot) && rf::command_feedback::read_diagnostics(*snapshot);
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestForwardedOrderFeedbackV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_forwarded_order_feedback(pending_fixes->image, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestSelectionOverflowV1(
    std::uint32_t maximum_extra, RONModBaseSelectionOverflowClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_selection_overflow(pending_fixes->image, maximum_extra, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestMinimapBoxSelectionV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_minimap_box_selection(pending_fixes->image, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRegisterMapTargetInputV1(const RONModBaseMapTargetListenerV1* listener,
    RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.register_map_target_input(pending_fixes->image, listener, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRegisterMapTargetInputV2(const RONModBaseMapTargetListenerV2* listener,
    RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.register_map_target_input_v2(pending_fixes->image, listener, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseFindLocalBuildingNearV1(std::int32_t type_index, std::int32_t world_x,
    std::int32_t world_y, std::uint32_t maximum_distance, const RONModBaseLocalBuildingSelectionV1* origin,
    RONModBaseLocalSelectedBuildingV1* building) noexcept {
    return rf::SimulationDispatch::find_local_building_near(type_index, world_x, world_y,
        maximum_distance, origin, building);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadLocalSelectedUnitsV1(std::int32_t type_index,
    RONModBaseLocalSelectedUnitV1* units, std::uint32_t capacity, RONModBaseLocalUnitSelectionV1* selection) noexcept {
    return rf::SimulationDispatch::read_local_selected_units(type_index, units, capacity, selection);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadRetiredUnitV1(const RONModBaseGarrisonObjectV1* unit,
    std::uint64_t generation, std::int32_t type_index, RONModBaseRetiredUnitV1* retirement) noexcept {
    return rf::SimulationDispatch::read_retired_unit(unit, generation, type_index, retirement);
}

extern "C" std::uint32_t WINAPI RoNModBaseRemoveGroundGarrisonSquadV1(const RONModBaseGarrisonObjectV1* captain,
    const RONModBaseGarrisonObjectV1* source, std::uint32_t* removed) noexcept {
    return rf::SimulationDispatch::remove_ground_garrison_squad(captain, source, removed);
}

extern "C" std::uint32_t WINAPI RoNModBaseLimitGroundUnitHealthV1(const RONModBaseGarrisonObjectV1* captain,
    std::uint32_t max_percent) noexcept {
    return rf::SimulationDispatch::limit_ground_unit_health(captain, max_percent);
}

extern "C" std::uint64_t WINAPI RoNModBaseReadResidentUnitGenerationV1(const RONModBaseGarrisonObjectV1* unit,
    std::int32_t type_index) noexcept {
    return rf::SimulationDispatch::read_resident_unit_generation(unit, type_index);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadLocalSelectedBuildingsV1(std::int32_t type_index,
    RONModBaseLocalSelectedBuildingV1* buildings, std::uint32_t capacity,
    RONModBaseLocalBuildingSelectionV1* selection) noexcept {
    return rf::SimulationDispatch::read_local_selected_buildings(type_index, buildings, capacity, selection);
}

extern "C" std::uint32_t WINAPI RoNModBaseReadLocalBuildingGarrisonV1(
    const RONModBaseLocalBuildingSelectionV1* origin, const RONModBaseLocalSelectedBuildingV1* building,
    RONModBaseLocalGarrisonOccupantV1* occupants, std::uint32_t capacity, std::uint32_t* count) noexcept {
    return rf::SimulationDispatch::read_local_building_garrison(origin, building, occupants, capacity, count);
}

extern "C" std::uint32_t WINAPI RoNModBaseRegisterFloatingMinimapControlV1(
    const RONModBaseMinimapControlV1* control, RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.register_minimap_control(pending_fixes->image, control, conflict, true); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRegisterMinimapControlV1(const RONModBaseMinimapControlV1* control,
    RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.register_minimap_control(pending_fixes->image, control, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRegisterMinimapMarkerObserverV1(
    const RONModBaseMinimapMarkerObserverV1* observer, RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.register_minimap_marker_observer(pending_fixes->image, observer, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRegisterMinimapBlipFilterV1(const RONModBaseMinimapBlipFilterV1* filter,
    RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.register_minimap_blip_filter(pending_fixes->image, filter, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestMinimapBlipBudgetV1(std::uint32_t vertices,
    RONModBaseMinimapBlipBudgetClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_minimap_blip_budget(pending_fixes->image, vertices, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestMinimapZoomV1(std::uint32_t maximum_zoom,
                                                                 RONModBaseMinimapZoomClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_minimap_zoom(pending_fixes->image, maximum_zoom, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestMinimapZoomProjectionV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_minimap_zoom_projection(pending_fixes->image, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestNukeScreenEffectsV1(
    std::uint32_t policy, RONModBaseNukeScreenEffectsClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_nuke_screen_effects(pending_fixes->image, policy, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestAudioBackendV1(
    std::uint32_t backend, RONModBaseAudioBackendClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_audio_backend(pending_fixes->image, backend, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestMinimapMountainStyleV1(std::uint32_t style,
    RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_minimap_mountain_style(pending_fixes->image, style, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestFastMountainPlacementV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_fast_mountain_placement(pending_fixes->image, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestWideMountainPointIndicesV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_wide_mountain_point_indices(pending_fixes->image, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestTerrainPickingV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_terrain_picking(pending_fixes->image, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestRectangularTerrainSurfaceV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_rectangular_terrain_surface(pending_fixes->image, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestTerrainBlendRuleV1(std::uint32_t rule,
    RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_terrain_blend_rule(pending_fixes->image, rule, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestGatherEdgeRefreshV1(std::uint32_t interval,
    RONModBaseGatherEdgeRefreshClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_gather_edge_refresh(pending_fixes->image, interval, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseReadGeneratedMountainDiagnosticsV1(
    RONModBaseGeneratedMountainDiagnosticsV1* out, std::uint32_t size) noexcept {
    return out && size == sizeof(*out) && rf::world_generation::read_mountain_report(*out);
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestGeneratedGroundV1(std::uint32_t rule,
    RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_generated_ground(pending_fixes->image, rule, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRegisterTreeVariantsV1(const wchar_t* name, std::uint32_t length,
    const RONModBaseTreeVariantV1* variants, std::uint32_t count, RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (!name || !length || length > 63) return RONMODBASE_HOOK_GROUP_REFUSED;
    try { return pending_fixes->plugins.register_tree_variants(pending_fixes->image, {name, length}, variants, count, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRegisterGeneratedOilPolicyV1(const wchar_t* name, std::uint32_t length,
    const RONModBaseGeneratedOilPolicyV1* policy, RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (!name || !length || length > 63) return RONMODBASE_HOOK_GROUP_REFUSED;
    try { return pending_fixes->plugins.register_generated_oil_policy({name, length}, policy, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestGeneratedForestFilterV1(const wchar_t* name, std::uint32_t length,
    const std::uint8_t* mask, std::uint32_t bytes, RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (!name || !length || length > 63) return RONMODBASE_HOOK_GROUP_REFUSED;
    try {
        return pending_fixes->plugins.request_generated_forest_filter(pending_fixes->image, {name, length},
                                                                      mask, bytes, conflict);
    }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestEdgeCanalGuardV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_edge_canal_guard(pending_fixes->image, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestLargeWorldResourceAssignmentV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (conflict) *conflict = {};
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_large_world_resource_assignment(pending_fixes->image, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRegisterWorldGeneratorV1(const RONModBaseWorldGeneratorV1* generator,
    RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.register_world_generator(pending_fixes->image, generator, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestTerrainNeighborBlendV1(const wchar_t* name, std::uint32_t length,
    RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (!name || !length || length > 63) return RONMODBASE_HOOK_GROUP_REFUSED;
    try { return pending_fixes->plugins.request_terrain_neighbor_blend(pending_fixes->image, {name, length}, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestSmokeUnderlayGuardV1(RONModBaseHookConflictV1* conflict) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_smoke_underlay_guard(pending_fixes->image, conflict); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseRequestTerrainTransitionBudgetV1(std::uint32_t limit,
    RONModBaseTerrainTransitionBudgetClaimV1* claim) noexcept {
    if (!pending_fixes) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    try { return pending_fixes->plugins.request_terrain_transition_budget(pending_fixes->image, limit, claim); }
    catch (const std::exception& error) { rf::runtime_event(error.what()); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_REFUSED;
}

extern "C" std::uint32_t WINAPI RoNModBaseQueryCameraZoomOutLimitV1(std::uint32_t* level) noexcept {
    if (!level) return RONMODBASE_CAMERA_ZOOM_INVALID_ARGUMENT;
    if (!initialized.load(std::memory_order_acquire)) return RONMODBASE_CAMERA_ZOOM_NOT_READY;
    if (!camera_zoom_level) return RONMODBASE_CAMERA_ZOOM_OFF;
    *level = camera_zoom_level;
    return RONMODBASE_CAMERA_ZOOM_OK;
}

extern "C" std::uint32_t WINAPI RoNFixesReadModEventV1(std::uint64_t after, RoNFixesModEventV1* event,
                                                        std::uint32_t size) noexcept {
    if (!initialized.load(std::memory_order_acquire) ||
        published_features.status("mod_observation") != RF_FEATURE_ACTIVE || !read_mod_event)
        return RF_MOD_EVENT_UNAVAILABLE;
    return read_mod_event(after, event, size);
}

extern "C" std::uint32_t WINAPI RoNModBaseQueryNativeHooksV1(
    std::uintptr_t image, std::uint32_t rva, std::uint32_t length, RONModBaseNativeHookV1* entries,
    std::uint32_t entry_size, std::uint32_t capacity, std::uint32_t* count) noexcept {
    if (!image || !length || static_cast<std::uint64_t>(rva) + length > (std::uint64_t{1} << 32) ||
        (!entries && capacity) || entry_size != sizeof(*entries) || !count)
        return RONMODBASE_HOOK_INVALID_ARGUMENT;
    if (!initialized.load(std::memory_order_acquire)) return RONMODBASE_HOOK_NOT_READY;
    try { return active_plugins->query_hooks(image, rva, length, entries, capacity, *count); }
    catch (...) { return RONMODBASE_HOOK_INTERNAL_ERROR; }
}

extern "C" std::uint32_t WINAPI RoNModBaseCheckNativeHooksV1(std::uint32_t* conflicts) noexcept {
    if (!conflicts) return RONMODBASE_HOOK_INVALID_ARGUMENT;
    if (!initialized.load(std::memory_order_acquire)) return RONMODBASE_HOOK_NOT_READY;
    try {
        *conflicts = active_plugins->check_hooks();
        return RONMODBASE_HOOK_OK;
    } catch (...) { return RONMODBASE_HOOK_INTERNAL_ERROR; }
}

extern "C" std::uint32_t WINAPI RoNModBaseGetLoadedPluginSettingsV1(
    std::uint32_t index, RONModBaseLoadedPluginSettingsV1* entry) noexcept {
    if (!entry || entry->size != sizeof(*entry) || !initialized.load(std::memory_order_acquire)) return 0;
    RONModBaseLoadedPluginSettingsV2 settings{};
    if (!active_plugins->settings_editor(index, settings)) return 0;
    *entry = {sizeof(*entry), settings.plugin_id, settings.editor};
    return 1;
}

extern "C" std::uint32_t WINAPI RoNModBaseGetLoadedPluginSettingsV2(
    std::uint32_t index, RONModBaseLoadedPluginSettingsV2* entry) noexcept {
    if (!entry || entry->size != sizeof(*entry) || !active_plugins) return 0;
    return active_plugins->settings_editor(index, *entry) ? 1u : 0u;
}

extern "C" DWORD WINAPI RoNFixesInitialize(void* opaque) noexcept {
    try {
        if(!opaque) return static_cast<DWORD>(rf::Status::invalid_request);
        const auto& request=*static_cast<const rf::BootstrapRequest*>(opaque);
        const bool with_workshop = request.version == rf::abi_version && request.size == sizeof(request);
        const bool with_outbox = with_workshop || (request.version == rf::abi_without_workshop
            && request.size == offsetof(rf::BootstrapRequest, workshop_mapping));
        const bool without_outbox = request.version == rf::abi_without_artifact_outbox
            && request.size == offsetof(rf::BootstrapRequest, artifact_mapping);
        if(request.magic!=rf::bootstrap_magic || (!with_outbox && !without_outbox)
            || request.config_path[0]==0 || request.log_path[0]==0
            || !std::ranges::any_of(request.config_path,[](wchar_t c){return c==0;})
            || !std::ranges::any_of(request.log_path,[](wchar_t c){return c==0;})) return static_cast<DWORD>(rf::Status::invalid_request);
        std::scoped_lock lock(initialization_mutex);
        if(initialized.load(std::memory_order_relaxed)) return static_cast<DWORD>(rf::Status::ok);
        rf::Log log(request.log_path);
        rf::configure_runtime_log(request.log_path);
        log.write("RONModBase 0.5.0; "+rf::environment_description());
        const std::filesystem::path path = rf::module_path();
        auto identity=rf::inspect_binary(path);
        log.write("Host="+rf::utf8(path.wstring())+" SHA256="+identity.sha256+" GUID="+identity.guid+" age="+std::to_string(identity.age));
        auto host=GetModuleHandleW(nullptr);
        HMODULE self{};
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&RoNFixesInitialize), &self)) return static_cast<DWORD>(rf::Status::internal_error);
#ifdef RONFIXES_TEST_HOST
        constexpr bool fixture = true;
        if(!is_fixture(host)) { log.write("Refused: probe DLL accepts only its compiled fixture marker"); return static_cast<DWORD>(rf::Status::unsupported_build); }
#else
        constexpr bool fixture = false;
        if(!rf::is_ee2024(identity)) { log.write("Refused: unsupported executable identity"); return static_cast<DWORD>(rf::Status::unsupported_build); }
#endif
        rf::Config config;
        try { config=rf::load_config(request.config_path); }
        catch(const std::exception& ex) { log.write(std::string("Configuration rejected: ")+ex.what()); return static_cast<DWORD>(rf::Status::configuration_error); }
        rf::Handle workshop_channel(with_workshop ? reinterpret_cast<HANDLE>(request.workshop_mapping) : nullptr);
        std::unique_ptr<const rf::WorkshopPlan, decltype(&UnmapViewOfFile)> workshop(
            workshop_channel ? static_cast<const rf::WorkshopPlan*>(
                MapViewOfFile(workshop_channel.get(), FILE_MAP_READ, 0, 0, sizeof(rf::WorkshopPlan))) : nullptr,
            &UnmapViewOfFile);
        if (workshop_channel && !workshop) {
            log.write("Cannot map approved Workshop plugin plan");
            return static_cast<DWORD>(rf::Status::invalid_request);
        }
        if constexpr (!fixture) {
            try { rf::apply_managed_plan(config, workshop.get()); }
            catch (const std::exception& ex) {
                log.write(std::string("Configuration rejected: ") + ex.what());
                return static_cast<DWORD>(rf::Status::configuration_error);
            }
        }
        rf::FeatureSnapshot features(config);
        rf::Handle restart_channel(reinterpret_cast<HANDLE>(request.restart_mapping));
        rf::Handle artifact_channel(with_outbox ? reinterpret_cast<HANDLE>(request.artifact_mapping) : nullptr);
        const auto shipped_plugins = std::filesystem::path(rf::module_path(self)).parent_path() / L"plugins";
        auto plugins = std::make_unique<rf::NativePlugins>(path, request.config_path, shipped_plugins,
            request.log_path, reinterpret_cast<std::uintptr_t>(restart_channel.get()),
            reinterpret_cast<std::uintptr_t>(artifact_channel.get()));
#ifdef RONFIXES_TEST_HOST
        auto target=GetProcAddress(host,"RoNFixesFixtureTarget");
        if(!target) return static_cast<DWORD>(rf::Status::unsupported_build);
        const auto pointer=reinterpret_cast<std::uint8_t*>(target);
        const std::vector<std::uint8_t> expected{0xb8,0x07,0,0,0,0xc3};
        const std::string_view probe_feature = config.enabled("multiplayer_search_recovery")
            ? "multiplayer_search_recovery" : config.enabled("farther_zoom") ? "farther_zoom" : "";
        features.set("farther_zoom", config.enabled("farther_zoom") ? RF_FEATURE_ACTIVE : RF_FEATURE_OFF);
        features.set("multiplayer_search_recovery", config.enabled("multiplayer_search_recovery") ? RF_FEATURE_ACTIVE : RF_FEATURE_OFF);
        features.set("multiplayer_search_failure", config.enabled("multiplayer_search_recovery") ? RF_FEATURE_ACTIVE_VIA_BUNDLE : RF_FEATURE_OFF);
        if (!probe_feature.empty()) {
            rf::HookRequest probe{"fixture_target",static_cast<std::uint32_t>(pointer-reinterpret_cast<std::uint8_t*>(host)),expected,rf::HookKind::inline_hook,reinterpret_cast<void*>(probe_destination)};
            probe.feature_id = probe_feature;
            plugins->queue(host, std::move(probe));
        }
#else
        for (auto& hook : rf::game_language::hooks(config.enabled("additive_mods") ||
                                                   config.enabled("mod_settings")))
            plugins->queue(host, std::move(hook));
        for (auto& hook : rf::tooltip_game::hooks(reinterpret_cast<std::uintptr_t>(host)))
            plugins->queue(host, std::move(hook));
#endif
        std::uint32_t requested_camera_zoom{};
        try {
            if constexpr (fixture) {
                plugins->prepare(config, features, log, fixture, workshop.get());
            } else {
                const SharedFixRequests requests(*plugins, host, requested_camera_zoom);
                plugins->prepare(config, features, log, fixture, workshop.get());
                if (requested_camera_zoom)
                    log.write("Camera zoom-out limit requested: " + std::to_string(requested_camera_zoom));
            }
        }
        catch (const std::exception& ex) {
            log.write(std::string("Plugin preflight rejected: ") + ex.what());
            return static_cast<DWORD>(rf::Status::plugin_error);
        }
        if constexpr (!fixture) {
            features.set("xml_patches", RF_FEATURE_UNAVAILABLE);
            try {
                auto overlay = rf::XmlPathDispatch::overlay_plan();
                if (plugins->try_queue_shared_group(host, std::span(&overlay, 1)) == RONMODBASE_HOOK_GROUP_OK)
                    features.set("xml_patches", RF_FEATURE_ACTIVE);
                else
                    log.write("XML patches: native load site already reserved");
            } catch (const std::exception& error) {
                log.write(std::string("XML patches unavailable: ") + error.what());
            }
        }
        if constexpr (!fixture) {
            if (rf::mod_settings::pilot_mode() != rf::mod_settings::PilotMode::off) {
                const auto resolve = reinterpret_cast<rf::mod_settings::FinalRules>(
                    plugins->find_export("mod_content",rf::mod_settings::final_export));
                if (!resolve || features.status("xml_patches") != RF_FEATURE_ACTIVE) {
                    log.write("virtual_xml: missing mod_content or final XML path service");
                    return static_cast<DWORD>(rf::Status::plugin_error);
                }
                if (rf::mod_settings::pilot_mode() == rf::mod_settings::PilotMode::solo) {
                    const auto guard = reinterpret_cast<std::uint32_t(__stdcall*)()>(
                        plugins->find_export("multiplayer_fingerprint",rf::mod_settings::virtual_lobby_export));
                    if (!guard || guard() != 1 || features.status("multiplayer_fingerprint") != RF_FEATURE_ACTIVE) {
                        log.write("virtual_xml: enable matching multiplayer_fingerprint for the Solo XML guard");
                        return static_cast<DWORD>(rf::Status::plugin_error);
                    }
                }
                rf::bind_final_rules(resolve);
            }
        }
        const auto bind_replay = reinterpret_cast<rf::mods::BindReplayArtifact>(
            plugins->find_export("mod_content", rf::mods::bind_replay_artifact_export));
        const auto bind_gameplay_input = reinterpret_cast<rf::mods::BindGameplayInput>(
            plugins->find_export("mod_content", rf::mods::bind_gameplay_input_export));
        bool replay_recording_ready = false;
        if constexpr (!fixture) {
            features.set(rf::replay_archive_feature, RF_FEATURE_OFF);
            features.set(rf::simulation_commands_feature, RF_FEATURE_OFF);
            const auto registrations = plugins->replay_commands();
            const auto has_simulation_commands = std::ranges::any_of(registrations, [](const auto& entry) {
                return entry.simulation.execute != nullptr;
            });
            const auto has_map_sizes = plugins->has_map_size_profiles();
            const auto has_object_capacity = plugins->has_object_capacity_profile();
            const bool recording_provider = plugins->has_replay_observation() && bind_replay && bind_gameplay_input;
            const bool bhs_ready = plugins->prepare_automatic_scripts(host, local_replay_session,
                config.bhs_order, recording_provider, log);
            if (!bhs_ready && std::ranges::any_of(config.bhs_order, &rf::automatic_scripts::Entry::enabled))
                return static_cast<DWORD>(rf::Status::plugin_error);
            const bool full_recording = recording_provider && features.status("mod_observation") == RF_FEATURE_ACTIVE;
            const bool can_record = (recording_provider && bhs_ready) ||
                (full_recording && (has_simulation_commands || has_map_sizes || has_object_capacity));
            if (has_simulation_commands) {
                features.set(rf::simulation_commands_feature, full_recording ? RF_FEATURE_ACTIVE : RF_FEATURE_UNAVAILABLE);
                plugins->refresh_network_inventory(features);
            }
            if (!registrations.empty() || has_map_sizes || has_object_capacity || bhs_ready) {
                features.set(rf::replay_archive_feature, RF_FEATURE_UNAVAILABLE);
                try {
                    const auto game = path.parent_path();
                    const auto inventory = std::make_shared<const rf::mods::GameplayInventory>(
                        rf::mods::inspect_gameplay_inventory(game, request.config_path,
                                                            rf::mods::steam_workshop_roots(game), plugins->gameplay_plugins(), nullptr, identity.sha256));
                    const rf::replay_playback::PackageEnvironment environment{path,
                        features.status("additive_mods") == RF_FEATURE_ACTIVE,
                        features.status("xml_patches") == RF_FEATURE_ACTIVE, inventory};
                    rf::replay_playback::configure(registrations, environment);
                    rf::host_commands::configure(registrations);
                    replay_executable_digest = identity.sha256;
                    if (can_record) rf::replay_recording::configure(registrations, environment);
                    replay_recording_ready = can_record;
                    features.set(rf::replay_archive_feature, RF_FEATURE_ACTIVE);
                } catch (const std::exception& error) {
                    replay_executable_digest.clear();
                    if (has_simulation_commands) {
                        features.set(rf::simulation_commands_feature, RF_FEATURE_UNAVAILABLE);
                        plugins->refresh_network_inventory(features);
                    }
                    log.write(std::string("Extended replay unavailable: ") + error.what());
                    if (has_object_capacity) return static_cast<DWORD>(rf::Status::plugin_error);
                }
            }
        }
        try { plugins->start(log, replay_recording_ready); }
        catch (const std::exception& ex) {
            log.write(std::string("Plugin startup rejected: ") + ex.what());
            return static_cast<DWORD>(rf::Status::plugin_error);
        }
        if constexpr (!fixture) {
            if (plugins->has_replay_observation()) {
                if (bind_replay)
                    bind_replay(rf::replay_recording::wants_promotion, rf::replay_recording::finish_promotion);
                if (bind_gameplay_input) {
                    bind_gameplay_input(observe_replay_gameplay_input);
                    rf::replay_playback::enable_gameplay_input_observation(true);
                }
                if (const auto bind_bhs_input = reinterpret_cast<rf::mods::BindGameplayInputV2>(
                        plugins->find_export("mod_content", rf::mods::bind_gameplay_input_v2_export)))
                    bind_bhs_input(rf::automatic_script_runtime::Runtime::observe);
            }
        }
        if constexpr (fixture) {
            if (config.enabled("mod_observation")) {
                plugins->start_context_callbacks(log);
                features.set("mod_observation", RF_FEATURE_ACTIVE);
            }
        } else if (features.status("mod_observation") == RF_FEATURE_ACTIVE) {
            const auto bind = reinterpret_cast<rf::BindContextDispatch>(
                plugins->find_export("mod_content", "RoNModBasePluginBindContextDispatchV1"));
            if (bind) {
                plugins->start_context_callbacks(log);
                bind(begin_context, end_context);
            }
            if (features.status(rf::simulation_commands_feature) == RF_FEATURE_ACTIVE ||
                plugins->has_object_capacity_profile()) {
                const bool lobby_bound = rf::replay_playback::bind_network_lobby(
                    reinterpret_cast<rf::multiplayer_fingerprint::BindReplayLobby>(plugins->find_export(
                        "multiplayer_fingerprint", rf::multiplayer_fingerprint::bind_replay_lobby_export)),
                    reinterpret_cast<rf::multiplayer_fingerprint::ConsumeReplayLobby>(plugins->find_export(
                        "multiplayer_fingerprint", rf::multiplayer_fingerprint::consume_replay_lobby_export)));
                if (!lobby_bound && plugins->has_object_capacity_profile() &&
                    features.status("multiplayer_fingerprint") == RF_FEATURE_ACTIVE) {
                    log.write("Object capacity replay lobby binding failed");
                    return static_cast<DWORD>(rf::Status::plugin_error);
                }
            }
            if (features.status(rf::simulation_commands_feature) == RF_FEATURE_ACTIVE) {
                rf::host_commands::enable_live_plugin_commands(true);
            }
            if (plugins->has_host_virtual_address_space()) {
                const auto admitted_host = reinterpret_cast<rf::multiplayer_fingerprint::ReadHostAuthority>(
                    plugins->find_export("multiplayer_fingerprint", rf::multiplayer_fingerprint::read_host_authority_export));
                if (!admitted_host && features.status("multiplayer_fingerprint") == RF_FEATURE_ACTIVE) {
                    log.write("Host virtual address-space sampling requires the matching multiplayer fingerprint provider");
                    return static_cast<DWORD>(rf::Status::plugin_error);
                }
                rf::host_commands::bind_host_authority(admitted_host);
                rf::host_commands::enable_host_virtual_address_space();
            }
        }
        if constexpr (!fixture) {
            rf::Handle channel(with_workshop ? reinterpret_cast<HANDLE>(request.status_mapping) : nullptr);
            auto startup = std::make_unique<LiveStatus>();
            auto channel_bytes=sizeof(rf::activation::Channel);
#ifdef RONMODBASE_LOAD_PROBE
            const bool monitored=rf::xml_load_test::pilot_enabled();
            if (monitored)
                channel_bytes=rf::xml_load_test::extension_offset<rf::activation::Channel>+sizeof(rf::xml_load_test::Outcome);
#endif
            if (channel) {
                startup->channel.reset(static_cast<rf::activation::Channel*>(
                    MapViewOfFile(channel.get(), FILE_MAP_WRITE, 0, 0, channel_bytes)));
                if (!startup->channel) {
                    log.write("Plugin startup rejected: cannot open status channel");
                    return static_cast<DWORD>(rf::Status::invalid_request);
                }
            }
#ifdef RONMODBASE_LOAD_PROBE
            if (monitored && (!startup->channel ||
                !rf::xml_load_test::outcome_writer.bind(*rf::xml_load_test::extension(startup->channel.get())))) {
                log.write("Plugin startup rejected: missing or incompatible XML monitor");
                return static_cast<DWORD>(rf::Status::invalid_request);
            }
#endif
            startup->plan = config;
            plugins->append_profile_labels(startup->plan);
            // A managed package can coexist with extra profile-only switches.
            for (const auto& [id, enabled] : config.fixes)
                startup->plan.planned_labels.try_emplace(id, id);
            // A sender can be registered even if replay configuration later fails.
            // Archive-only receivers do not require live command admission.
            const auto registrations = plugins->replay_commands();
            if (!config.planned_labels.empty() && (plugins->has_host_virtual_address_space() ||
                std::ranges::any_of(registrations, [](const auto& entry) { return entry.sender_claimed; }))) {
                const std::string id(rf::simulation_commands_feature);
                startup->plan.planned_labels[id] = startup->german
                    ? "Live-Befehle (Modbeobachtung und Replay-Aufzeichnung)"
                    : "Live commands (mod observation and replay recording)";
                startup->plan.planned_required.insert(id);
                startup->plan.fixes[id] = true;
            }
            for (const auto& [id, label] : startup->plan.planned_labels) {
                // Configured IDs begin as UNAVAILABLE. Only an actual provider or a resolved
                // declaration can establish that a failed request is local.
                const bool profile_feature = !config.planned_labels.contains(id);
                const bool unclassified_request = profile_feature && startup->plan.enabled(id);
                if (plugins->requires_sync(id, unclassified_request)) startup->plan.planned_required.insert(id);
                const auto actual = plugins->status(id, features.status(id));
                if (profile_feature) rf::activation::observe_profile(startup->plan, id, actual);
                startup->actual.set(id, actual);
            }
            startup->inventory = plugins->activation_inventory(startup->actual,startup->german);
            if (!startup->send(false, &log)) return static_cast<DWORD>(rf::Status::plugin_error);
            if (channel) {
                live_status = std::move(startup);
                plugins->observe_renderer(publish_renderer_status);
            }
        }
        HMODULE pinned{};
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&RoNFixesInitialize),&pinned)) return static_cast<DWORD>(rf::Status::internal_error);
        read_mod_event = reinterpret_cast<RoNFixesReadModEventV1Fn>(
            plugins->find_export("mod_content", "RoNFixesPluginReadModEventV1"));
        plugins->retain();
        active_plugins = plugins.release();
        if constexpr (!fixture) {
            const auto admitted_simulation = reinterpret_cast<rf::multiplayer_fingerprint::ReadReplaySimulation>(
                active_plugins->find_export("multiplayer_fingerprint", rf::multiplayer_fingerprint::read_replay_simulation_export));
            rf::replay_recording::bind_network_simulation(admitted_simulation);
            rf::host_commands::bind_network_simulation(admitted_simulation);
            rf::map_size_profiles::Dispatch::bind_network_simulation(admitted_simulation);
            rf::tooltip_game::publish(active_plugins->tooltip_values());
        }
        published_features = std::move(features);
        camera_zoom_level = requested_camera_zoom;
        initialized.store(true, std::memory_order_release);
        return static_cast<DWORD>(rf::Status::ok);
    } catch(const std::exception& ex) {
        OutputDebugStringA(ex.what()); return static_cast<DWORD>(rf::Status::internal_error);
    } catch(...) { return static_cast<DWORD>(rf::Status::internal_error); }
}
BOOL WINAPI DllMain(HINSTANCE module,DWORD reason,LPVOID) {
    if(reason==DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(module);
    return TRUE;
}
