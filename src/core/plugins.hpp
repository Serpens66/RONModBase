#pragma once

#include "features.hpp"
#include <RoNFixes/plugins.h>
#include <RoNFixes/native_hooks.h>
#include <RoNFixes/settings_ui.h>
#include <RoNFixes/xml_paths.h>
#include <RoNFixes/tooltip_values.h>
#include <RoNFixes/city_capture.h>
#include <RoNFixes/buildings.h>
#include <RoNFixes/economy.h>
#include <RoNFixes/simulation.h>
#include <RoNFixes/river_search.h>
#include <RoNFixes/path_search_budget.h>
#include <RoNFixes/path_tree_cache.h>
#include <RoNFixes/random_ranges.h>
#include <RoNFixes/territory_border.h>
#include <RoNFixes/minimap_terrain.h>
#include <RoNFixes/terrain.h>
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
    std::uint32_t try_queue_xml_path(void* image, bool exact);
public:
    NativePlugins(const std::filesystem::path& game, const std::filesystem::path& profile,
                  const std::filesystem::path& builtins, const std::filesystem::path& log,
                  std::uintptr_t restart_mapping, std::uintptr_t artifact_mapping);
    ~NativePlugins();
    bool preparing_plugin() const noexcept;
    std::uint32_t register_tooltip_value(const RONModBaseTooltipValueRegistrationV1* registration,
                                         RONModBaseTooltipValueResultV1* result);
    const TooltipValues& tooltip_values() const noexcept;
    std::uint32_t request_world_coordinate_capacity(void* image, std::uint32_t minimum_entries_per_side,
                                                    RONModBaseHookConflictV1* conflict);
    std::uint32_t request_territory_budget(void* image, std::uint32_t blocks, std::uint32_t* accepted);
    std::uint32_t request_river_search_budget(void* image, std::uint32_t budget, RONModBaseRiverSearchClaimV1* claim);
    std::uint32_t request_path_tree_cache(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_path_search_budget(void* image, std::uint32_t block, std::uint32_t tile,
                                            RONModBasePathSearchBudgetClaimV1* claim);
    std::uint32_t request_integer_random_mapping(void* image, std::uint32_t mapping, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_territory_border_opacity(void* image, std::uint32_t opacity,
                                                  RONModBaseTerritoryBorderOpacityClaimV1* claim);
    std::uint32_t request_wide_border_cleanup(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_wide_border_cache(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_wide_border_morph(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_wide_border_geometry(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_minimap_drag_center(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_minimap_zoom(void* image, std::uint32_t maximum_zoom, RONModBaseMinimapZoomClaimV1* claim);
    std::uint32_t request_minimap_zoom_projection(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_minimap_mountain_style(void* image, std::uint32_t style, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_fast_mountain_placement(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_wide_mountain_point_indices(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_terrain_picking(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_rectangular_terrain_surface(void* image, RONModBaseHookConflictV1* conflict);
    std::uint32_t request_terrain_transition_budget(void* image, std::uint32_t limit,
                                                    RONModBaseTerrainTransitionBudgetClaimV1* claim);
    std::uint32_t subscribe_xml_path(void* image, RONModBaseResolveXmlPathV1Fn resolve);
    std::uint32_t claim_xml_paths(void* image, std::span<const RONModBaseXmlPathClaimV1> paths,
                                  RONModBaseXmlPathConflictV1* conflict);
    std::uint32_t subscribe_city_capture(void* image, const RONModBaseCityCaptureSubscriberV1& subscription);
    std::uint32_t subscribe_building_completed(void* image, RONModBaseOnBuildingCompletedV1Fn completed);
    std::uint32_t subscribe_construction_check(void* image, const RONModBaseConstructionSubscriberV1& subscription);
    std::uint32_t subscribe_construction_work(void* image, const RONModBaseConstructionWorkSubscriberV1& subscription);
    std::uint32_t subscribe_economy(void* image, const RONModBaseEconomySubscriberV1& subscription);
    std::uint32_t subscribe_simulation_frame(void* image, RONModBaseOnSimulationFrameV1Fn callback);
    std::uint32_t subscribe_simulation_rules(void* image, const RONModBaseSimulationRulesV1& rules,
                                             RONModBaseHookConflictV1* conflict);
    void queue(void* image, HookRequest hook);
    std::uint32_t try_queue_shared_group(void* image, std::span<HookRequest> hooks,
                                         RONModBaseHookConflictV1* conflict = nullptr);
    std::uint32_t try_queue_shared(void* image, HookRequest hook, bool replace);
    void prepare(Config& config, FeatureSnapshot& features, Log& log, bool fixture, const WorkshopPlan* workshop);
    void start(Log& log);
    void retain() noexcept;
    void start_context_callbacks(Log& log);
    void* begin_context(const char* mode) noexcept;
    std::uint32_t query_hooks(std::uintptr_t image, std::uint32_t rva, std::uint32_t length,
                              RONModBaseNativeHookV1* entries, std::uint32_t capacity, std::uint32_t& count);
    std::uint32_t check_hooks();
    std::uint32_t status(std::string_view feature, std::uint32_t published) const noexcept;
    bool settings_editor(std::uint32_t index, RONModBaseLoadedPluginSettingsV1& entry) const noexcept;
    FARPROC find_export(std::string_view plugin, const char* name) const noexcept;
};
}
