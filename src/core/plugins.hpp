#pragma once

#include "features.hpp"
#include "automatic_scripts.hpp"
#include "mods/gameplay_inventory.hpp"
#include "game/ee2024/replay_playback.hpp"
#include <RoNFixes/plugins.h>
#include <RoNFixes/native_hooks.h>
#include <RoNFixes/settings_ui.h>
#include <RoNFixes/xml_paths.h>
#include <RoNFixes/tooltip_values.h>
#include <RoNFixes/city_capture.h>
#include <RoNFixes/buildings.h>
#include <RoNFixes/economy.h>
#include <RoNFixes/simulation.h>
#include <RoNFixes/command_packages.h>
#include <RoNFixes/river_search.h>
#include <RoNFixes/shared_fixes.h>
#include <RoNFixes/object_capacity.h>
#include <RoNFixes/path_search_budget.h>
#include <RoNFixes/path_tree_cache.h>
#include <RoNFixes/random_ranges.h>
#include <RoNFixes/territory_border.h>
#include <RoNFixes/minimap_terrain.h>
#include <RoNFixes/screen_effects.h>
#include <RoNFixes/audio_backend.h>
#include <RoNFixes/selection_orders.h>
#include <RoNFixes/terrain.h>
#include <RoNFixes/world_generation.h>
#include <RoNFixes/tree_visuals.h>
#include <windows.h>
#include <filesystem>
#include <memory>
#include <span>

namespace rf {
class Log;
class TooltipValues;
struct HookRequest;
struct WorkshopPlan;

class NativePlugins {
    struct State;
    std::unique_ptr<State> state_;
    std::uint32_t try_queue_xml_path(void* image, bool exact, bool textures = false);
    std::uint32_t register_command(void* image, replay_playback::CurrentSession session,
        const host_commands::Registration& command, RONModBaseReplayCommandConflictV1* conflict,
        std::vector<HookRequest> additional_plans = {}, RONModBaseHookConflictV1* hook_conflict = nullptr);
public:
    NativePlugins(const std::filesystem::path& game, const std::filesystem::path& profile,
                  const std::filesystem::path& builtins, const std::filesystem::path& log,
                  std::uintptr_t restart_mapping, std::uintptr_t artifact_mapping);
    ~NativePlugins();
    bool preparing_plugin() const noexcept;
    std::uint32_t register_replay_command(void* image, replay_playback::CurrentSession session,
                                          const RONModBaseReplayCommandV1* command,
                                          RONModBaseReplayCommandConflictV1* conflict);
    std::uint32_t register_simulation_command(void* image, replay_playback::CurrentSession session,
        const RONModBaseSimulationCommandV1* command, RONModBaseReplayCommandConflictV1* conflict);
    std::uint32_t claim_simulation_command_sender(void* image, std::uint32_t kind, std::uint32_t version,
        RONModBaseSimulationCommandSenderV1* sender, RONModBaseReplayCommandConflictV1* conflict);
    std::span<const host_commands::Registration> replay_commands() const noexcept;
    bool has_map_size_profiles() const noexcept;
    bool has_object_capacity_profile() const noexcept;
    bool has_replay_observation() const noexcept;
    bool prepare_automatic_scripts(void* image, replay_playback::CurrentSession session,
                                   const automatic_scripts::Order& order, bool record, Log& log);
    std::uint32_t request_object_capacity(void* image, replay_playback::CurrentSession session,
        const RONModBaseObjectCapacityProfileV1* profile, RONModBaseObjectCapacityClaimV1* claim);
    std::uint32_t claim_map_size_profiles(void* image, replay_playback::CurrentSession session,
        std::span<const map_size_profiles::Profile> profiles, RONModBaseMapSizeProfilesConflictV1* conflict,
        std::span<const RONModBaseXmlPathClaimV1> paths = {}, RONModBaseXmlPathConflictV1* path_conflict = nullptr,
        bool share_identical_content = false);
    std::uint32_t set_map_size_profile_label(unsigned style, unsigned slot, std::wstring_view label,
                                              RONModBaseMapSizeProfilesConflictV1* conflict);
    void refresh_network_inventory(const FeatureSnapshot& snapshot);
    std::uint32_t register_tooltip_value(const RONModBaseTooltipValueRegistrationV1* registration,
                                         RONModBaseTooltipValueResultV1* result);
    const TooltipValues& tooltip_values() const noexcept;
    std::uint32_t request_stock_scenario_export(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_unit_slot_notifications(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_unit_slot_room(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_world_coordinate_capacity(void* image, std::uint32_t minimum_entries_per_side,
                                                    RONModBaseHookConflictV1* conflict);
    std::uint32_t request_embark_search_radius(void* image, std::uint32_t cells,
        RONModBaseEmbarkSearchRadiusClaimV1* claim);
    std::uint32_t request_object_lifetimes(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_embark_retry(void* image, std::uint32_t frames, RONModBaseEmbarkRetryClaimV1* claim);
    std::uint32_t request_unit_exit_placement(void* image, std::uint32_t radius,
        RONModBaseUnitExitPlacementClaimV1* claim);
    std::uint32_t request_air_garrison_roster(void* image, std::uint32_t aircraft,
        RONModBaseAirGarrisonRosterClaimV1* claim);
    std::uint32_t request_garrison_rule(void* image, std::uint32_t building, std::uint32_t domain,
        std::uint32_t behavior, RONModBaseGarrisonClaimV1* claim);
    std::uint32_t request_boat_collision_rule(void* image, std::uint32_t type, std::uint32_t behavior,
                                               RONModBaseBoatCollisionClaimV1* claim);
    std::uint32_t request_unit_soft_collision(void* image, std::uint32_t relationship,
        RONModBaseUnitSoftCollisionClaimV1* claim);
    std::uint32_t request_commerce_rate_ceiling(void* image, std::uint32_t ceiling,
        RONModBaseCommerceRateCeilingClaimV1* claim);
    std::uint32_t request_ai_spy_production_ratio(void* image, std::uint32_t combat_per_spy,
        RONModBaseAiSpyProductionRatioClaimV1* claim);
    std::uint32_t request_caravan_capacity_multiplier(void* image, std::uint32_t multiplier,
        RONModBaseCaravanCapacityMultiplierClaimV1* claim);
    std::uint32_t request_city_capacity_table(void* image, const RONModBaseCityCapacityTableV1* table,
        RONModBaseCityCapacityClaimV1* claim);
    std::uint32_t request_ai_city_spacing(void* image, std::uint32_t factor,
        RONModBaseAiCitySpacingClaimV1* claim);
    std::uint32_t request_ai_economy_divisor(void* image, std::uint32_t cap,
        RONModBaseAiEconomyDivisorClaimV1* claim);
    std::uint32_t request_ai_unit_planning(void* image, const RONModBaseAiUnitPlanningLimitsV1* limits,
        RONModBaseAiUnitPlanningClaimV1* claim);
    std::uint32_t request_ai_training_limit(void* image, std::uint32_t rule, std::uint32_t value,
        RONModBaseAiTrainingLimitClaimV1* claim);
    std::uint32_t request_ai_aircraft_order_filter(void* image, std::int32_t aircraft_line, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_ai_gather_point_filter(void* image, std::int32_t building_type, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_autonomous_targeting(void* image, std::uint32_t rule, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_army_targeting(void* image, const RONModBaseArmyTargetingSettingsV1* settings,
                                        RONModBaseArmyTargetingClaimV1* claim);
    std::uint32_t request_army_flanking(void* image, const RONModBaseArmyFlankingSettingsV1* settings,
                                        RONModBaseArmyFlankingClaimV1* claim);
    std::uint32_t request_army_admission(void* image, std::uint32_t rule, RONModBaseArmyAdmissionClaimV1* claim);
    std::uint32_t request_territory_budget(void* image, std::uint32_t blocks, std::uint32_t* accepted);
    std::uint32_t request_river_search_budget(void* image, std::uint32_t budget, RONModBaseRiverSearchClaimV1* claim);
    std::uint32_t request_path_tree_cache(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_caravan_search_resumes(void* image, std::uint32_t attempts, std::uint32_t capacity,
        std::uint32_t idle, RONModBaseCaravanSearchResumesClaimV1* claim);
    std::uint32_t request_caravan_search_budget(void* image, std::uint32_t allowance, std::uint32_t minimum,
                                                RONModBaseCaravanSearchBudgetClaimV1* claim);
    std::uint32_t request_army_mustering(void* image, std::uint32_t divisor, std::uint32_t maximum,
                                        RONModBaseArmyMusteringClaimV1* claim);
    std::uint32_t request_unit_path_slices(void* image, std::uint32_t allowance,
                                           RONModBaseUnitPathSlicesClaimV1* claim);
    std::uint32_t request_path_search_quota(void* image, std::uint32_t multiplier, std::uint32_t grants,
                                           RONModBasePathSearchQuotaClaimV1* claim);
    std::uint32_t request_path_search_budget(void* image, std::uint32_t block, std::uint32_t tile,
                                            RONModBasePathSearchBudgetClaimV1* claim);
    std::uint32_t request_integer_random_mapping(void* image, std::uint32_t mapping, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_wide_region_candidates(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_weighted_region_choice(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_territory_border_opacity(void* image, std::uint32_t opacity,
                                                  RONModBaseTerritoryBorderOpacityClaimV1* claim);
    std::uint32_t request_territory_border_width(void* image, float multiplier,
                                               RONModBaseTerritoryBorderWidthClaimV1* claim);
    std::uint32_t request_wide_border_cleanup(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_wide_border_cache(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_wide_border_morph(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_wide_border_geometry(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_local_colored_pings(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t register_local_hud_tick(void* image, const RONModBaseLocalHudListenerV1* listener,
        RONModBaseHookConflictV1* conflict);
    std::uint32_t request_nuke_screen_effects(void* image, std::uint32_t policy, RONModBaseNukeScreenEffectsClaimV1* claim);
    std::uint32_t request_audio_backend(void* image, std::uint32_t backend, RONModBaseAudioBackendClaimV1* claim);
    std::uint32_t request_minimap_drag_center(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_minimap_zoom(void* image, std::uint32_t maximum_zoom, RONModBaseMinimapZoomClaimV1* claim);
    std::uint32_t register_map_target_input(void* image, const RONModBaseMapTargetListenerV1* listener,
        RONModBaseHookConflictV1* conflict);
    std::uint32_t register_map_target_input_v2(void* image, const RONModBaseMapTargetListenerV2* listener,
        RONModBaseHookConflictV1* conflict);
    std::uint32_t register_minimap_control(void* image, const RONModBaseMinimapControlV1* control,
        RONModBaseHookConflictV1* conflict, bool floating = false);
    std::uint32_t register_minimap_marker_observer(void* image, const RONModBaseMinimapMarkerObserverV1* observer,
        RONModBaseHookConflictV1* conflict);
    std::uint32_t register_minimap_blip_filter(void* image, const RONModBaseMinimapBlipFilterV1* filter,
        RONModBaseHookConflictV1* conflict);
    std::uint32_t request_minimap_blip_budget(void* image, std::uint32_t vertices, RONModBaseMinimapBlipBudgetClaimV1* claim);
    std::uint32_t request_forwarded_order_feedback(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_sent_group_cache(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_host_virtual_address_space(void* image, replay_playback::CurrentSession session,
        RONModBaseHookConflictV1* conflict);
    bool has_host_virtual_address_space() const noexcept;
    std::uint32_t request_selection_overflow(void* image, std::uint32_t maximum_extra, RONModBaseSelectionOverflowClaimV1* claim);
    std::uint32_t register_native_group_order_capture(void* image, const RONModBaseNativeGroupCaptureListenerV1* listener,
        RONModBaseHookConflictV1* conflict);
    std::uint32_t register_native_group_order_turn(void* image, const RONModBaseNativeGroupOrderListenerV1* listener,
        RONModBaseHookConflictV1* conflict);
    std::uint32_t request_named_selection_area_spell(void* image, replay_playback::CurrentSession session,
                                                       RONModBaseReplayCommandConflictV1* conflict);
    std::uint32_t request_named_selection_spells(void* image, replay_playback::CurrentSession session,
        RONModBaseReplayCommandConflictV1* conflict);
    std::uint32_t request_selection_group_spells(void* image, replay_playback::CurrentSession session,
        RONModBaseReplayCommandConflictV1* conflict);
    std::uint32_t request_minimap_box_selection(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_minimap_zoom_projection(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_minimap_mountain_style(void* image, std::uint32_t style, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_fast_mountain_placement(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_edge_canal_guard(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_large_world_resource_assignment(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_wide_mountain_point_indices(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_terrain_picking(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_terrain_blend_rule(void* image, std::uint32_t rule, RONModBaseHookConflictV1* conflict);
    std::uint32_t register_world_generator(void* image, const RONModBaseWorldGeneratorV1* generator,
                                           RONModBaseHookConflictV1* conflict);
    std::uint32_t request_gather_edge_refresh(void* image, std::uint32_t interval, RONModBaseGatherEdgeRefreshClaimV1* claim);
    std::uint32_t request_generated_ground(void* image, std::uint32_t rule, RONModBaseHookConflictV1* conflict);
    std::uint32_t register_generated_oil_policy(std::wstring_view name, const RONModBaseGeneratedOilPolicyV1* policy,
                                                RONModBaseHookConflictV1* conflict);
    std::uint32_t request_generated_forest_filter(void* image, std::wstring_view name, const std::uint8_t* mask,
                                                   std::uint32_t bytes, RONModBaseHookConflictV1* conflict);
    std::uint32_t register_tree_variants(void* image, std::wstring_view name, const RONModBaseTreeVariantV1* variants,
                                         std::uint32_t count, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_terrain_neighbor_blend(void* image, std::wstring_view name, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_smoke_underlay_guard(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_rectangular_terrain_surface(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_terrain_transition_budget(void* image, std::uint32_t limit,
                                                    RONModBaseTerrainTransitionBudgetClaimV1* claim);
    std::uint32_t subscribe_xml_path(void* image, RONModBaseResolveXmlPathV1Fn resolve);
    std::uint32_t claim_xml_paths(void* image, std::span<const RONModBaseXmlPathClaimV1> paths,
                                  RONModBaseXmlPathConflictV1* conflict, bool textures = false,
                                  bool share_identical_content = false);
    std::uint32_t claim_category_labels(void* image, std::span<const RONModBaseCategoryLabelV1> labels,
        RONModBaseCategoryLabelConflictV1* conflict);
    std::uint32_t claim_map_style_label(void* image, std::uint32_t id, const wchar_t* key,
                                        const wchar_t* label, RONModBaseMapStyleLabelConflictV1* conflict);
    std::uint32_t subscribe_assimilation_upgrade(void* image, RONModBaseCheckAssimilationUpgradeV1Fn callback,
        RONModBaseHookConflictV1* conflict);
    std::uint32_t subscribe_city_capture_refusal(RONModBaseOnCityCaptureRefusedV1Fn callback);
    std::uint32_t subscribe_city_capture(void* image, const RONModBaseCityCaptureSubscriberV1& subscription);
    std::uint32_t subscribe_building_completed(void* image, RONModBaseOnBuildingCompletedV1Fn completed);
    std::uint32_t subscribe_construction_check(void* image, const RONModBaseConstructionSubscriberV1& subscription);
    std::uint32_t subscribe_unit_training(void* image, RONModBaseOnUnitTrainingV1Fn callback,
        RONModBaseHookConflictV1* conflict);
    std::uint32_t subscribe_construction_diagnostic(void* image, RONModBaseOnConstructionDiagnosticV1Fn callback,
        RONModBaseHookConflictV1* conflict);
    std::uint32_t subscribe_placement_check(void* image, std::uint32_t source,
        RONModBaseOnPlacementCheckV1Fn callback, RONModBaseHookConflictV1* conflict);
    std::uint32_t subscribe_construction_work(void* image, const RONModBaseConstructionWorkSubscriberV1& subscription);
    std::uint32_t subscribe_economy(void* image, const RONModBaseEconomySubscriberV1& subscription);
    std::uint32_t request_solo_checksum_shortcut(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t subscribe_command_packages(void* image, const RONModBaseCommandPackageSubscriberV1& subscription,
        RONModBaseHookConflictV1* conflict);
    std::uint32_t subscribe_simulation_frame(void* image, RONModBaseOnSimulationFrameV1Fn callback);
    std::uint32_t subscribe_simulation_rules(void* image, const RONModBaseSimulationRulesV1& rules,
                                             RONModBaseHookConflictV1* conflict, std::string_view state_name = {});
    void queue(void* image, HookRequest hook);
    std::uint32_t try_queue_simulation_work(void* image, std::span<HookRequest> work_hooks,
        std::string_view state_id, const RONModBaseSimulationStateV1* checkpoint, RONModBaseHookConflictV1* conflict);
    std::uint32_t try_queue_shared_group(void* image, std::span<HookRequest> hooks,
                                         RONModBaseHookConflictV1* conflict = nullptr);
    std::uint32_t try_queue_shared(void* image, HookRequest hook, bool replace);
    void prepare(Config& config, FeatureSnapshot& features, Log& log, bool fixture, const WorkshopPlan* workshop);
    void start(Log& log, bool replay_recording_ready = false);
    // Copy the same effective records offered to compatibility plugins during start.
    std::vector<mods::NativeGameplayPlugin> gameplay_plugins() const;
    std::string activation_inventory(const FeatureSnapshot& actual, bool german) const;
    void append_profile_labels(Config& plan) const;
    bool requires_sync(std::string_view id, bool if_unowned) const noexcept;
    void observe_renderer(void (*observer)(bool) noexcept) noexcept;
    void retain() noexcept;
    void start_context_callbacks(Log& log);
    void* begin_context(const char* mode) noexcept;
    std::uint32_t query_hooks(std::uintptr_t image, std::uint32_t rva, std::uint32_t length,
                              RONModBaseNativeHookV1* entries, std::uint32_t capacity, std::uint32_t& count);
    std::uint32_t check_hooks();
    std::uint32_t status(std::string_view feature, std::uint32_t published) const noexcept;
    bool settings_editor(std::uint32_t index, RONModBaseLoadedPluginSettingsV2& entry) const noexcept;
    FARPROC find_export(std::string_view plugin, const char* name) const noexcept;

private:
    std::uint32_t reserve_native_group_order_hooks(void* image, bool capture, RONModBaseHookConflictV1* conflict);
};
}
