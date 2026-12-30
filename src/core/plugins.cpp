#include "plugins.hpp"
#ifdef RONMODBASE_LOAD_PROBE
#include "load_probe.hpp"
#include "mods/virtual_rules.hpp"
#endif
#include "mods/tooltip_values.hpp"
#include "game/ee2024/replay_recording.hpp"
#include "game/ee2024/selection_orders_service.hpp"
#include "game/ee2024/command_feedback.hpp"
#include "game/ee2024/group_append.hpp"
#include "game/ee2024/local_colored_pings.hpp"
#include "game/ee2024/selection_named_spells.hpp"
#include "platform.hpp"
#include "workshop_plan.hpp"
#include "mods/mod_settings.hpp"
#include "mods/installed_packages.hpp"
#include "mods/mod_settings_paths.hpp"
#include <RoNFixes/hook_groups.h>
#include <RoNFixes/settings.h>
#include "hooks/manager.hpp"
#include "hooks/context_dispatch.hpp"
#include "hooks/renderer_module.hpp"
#include "game/ee2024/territory_budget.hpp"
#include "game/ee2024/ai_city_spacing.hpp"
#include "game/ee2024/ai_economy_divisor.hpp"
#include "game/ee2024/ai_spy_production.hpp"
#include "game/ee2024/ai_training_limits.hpp"
#include "game/ee2024/ai_unit_planning.hpp"
#include "game/ee2024/army_admission.hpp"
#include "game/ee2024/army_targeting.hpp"
#include "game/ee2024/autonomous_targeting.hpp"
#include "game/ee2024/ai_gather_points.hpp"
#include "game/ee2024/aircraft_orders.hpp"
#include "game/ee2024/caravan_capacity.hpp"
#include "game/ee2024/city_capacity.hpp"
#include "game/ee2024/commerce_rate_ceiling.hpp"
#include "game/ee2024/embark_search.hpp"
#include "game/ee2024/unit_soft_collision.hpp"
#include "game/ee2024/boat_collision.hpp"
#include "game/ee2024/garrison_rules.hpp"
#include "game/ee2024/air_garrison_roster.hpp"
#include "game/ee2024/unit_exit_placement.hpp"
#include "game/ee2024/placement_checks.hpp"
#include "game/ee2024/territory_border.hpp"
#include "game/ee2024/border_cache.hpp"
#include "game/ee2024/border_cleanup.hpp"
#include "game/ee2024/border_geometry.hpp"
#include "game/ee2024/border_morph.hpp"
#include "game/ee2024/border_morph_producers.hpp"
#include "game/ee2024/random_ranges.hpp"
#include "game/ee2024/path_search_budget.hpp"
#include "game/ee2024/unit_path_slices.hpp"
#include "game/ee2024/army_mustering.hpp"
#include "game/ee2024/caravan_search_budget.hpp"
#include "game/ee2024/caravan_search_resume.hpp"
#include "game/ee2024/simulation_work.hpp"
#include "game/ee2024/automatic_script_runtime.hpp"
#include "game/ee2024/path_tree_cache.hpp"
#include "game/ee2024/minimap_mountains.hpp"
#include "game/ee2024/nuke_screen_effects.hpp"
#include "game/ee2024/audio_backend.hpp"
#include "game/ee2024/unit_slot_room.hpp"
#include "game/ee2024/object_capacity.hpp"
#include "core/object_capacity_claims.hpp"
#include "game/ee2024/minimap_drag.hpp"
#include "game/ee2024/minimap_projection.hpp"
#include "game/ee2024/minimap_zoom.hpp"
#include "game/ee2024/map_target_input.hpp"
#include "game/ee2024/minimap_blip_filter.hpp"
#include "game/ee2024/minimap_lifecycle.hpp"
#include "game/ee2024/minimap_selection.hpp"
#include "game/ee2024/mountain_placement.hpp"
#include "game/ee2024/mountain_point_indices.hpp"
#include "game/ee2024/terrain_picking.hpp"
#include "game/ee2024/scenario_import.hpp"
#include "game/ee2024/terrain_blends.hpp"
#include "game/ee2024/world_generation.hpp"
#include "game/ee2024/tree_visuals.hpp"
#include "game/ee2024/world_ground.hpp"
#include "game/ee2024/gather_edge_refresh.hpp"
#include "game/ee2024/smoke_underlay.hpp"
#include "game/ee2024/terrain_surface.hpp"
#include "game/ee2024/world_coordinates.hpp"
#include <RoNFixes/world_coordinates.h>
#include "game/ee2024/terrain_transition_budget.hpp"
#include "hooks/xml_path.hpp"
#include "hooks/city_capture.hpp"
#include "hooks/buildings.hpp"
#include "hooks/economy.hpp"
#include "hooks/simulation.hpp"
#include "hooks/command_packages.hpp"
#include "hooks/simulation_state.hpp"
#include "hooks/river_search.hpp"
#include "fixes/additive_mods/rules.hpp"
#include <psapi.h>
#include <atomic>
#include <cmath>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <algorithm>
#include <cstring>
#include <format>

namespace rf {
namespace {

// Revise when shared simulation SDK implementations change gameplay semantics.
constexpr std::string_view simulation_sdk_contract = "engine:simulation_sdk=3\n";

HookRequest copy_hook(const RoNFixesHookV1& hook, std::string_view owner) {
    if (hook.size != sizeof(hook) || !hook.image || !hook.name || !*hook.name ||
        !hook.expected || hook.expected_size < 5 ||
        (hook.kind != RF_HOOK_MID && hook.kind != RF_HOOK_INLINE))
        throw std::runtime_error(std::string(owner) + ": invalid hook descriptor");
    const auto kind = hook.kind == RF_HOOK_MID ? HookKind::mid_hook : HookKind::inline_hook;
    return {hook.name, hook.rva, {hook.expected, hook.expected + hook.expected_size},
        kind, hook.destination, hook.original_out,
        hook.feature_id && *hook.feature_id
            ? std::string(hook.feature_id) : std::string(owner), std::string(owner)};
}

struct GroupEntry {
    void* image;
    HookRequest request;
};

std::vector<GroupEntry> copy_group(const RONModBaseHookGroupV1* group, std::string_view owner,
                                   bool allow_empty = false) {
    if (!group || group->size != sizeof(*group) ||
        (!allow_empty && !group->hook_count && !group->patch_count) ||
        (group->hook_count && !group->hooks) || (group->patch_count && !group->patches) ||
        group->hook_count > UINT32_MAX - group->patch_count)
        throw std::runtime_error(std::string(owner) + ": invalid native group descriptor");
    std::vector<GroupEntry> entries;
    entries.reserve(group->hook_count + group->patch_count);
    for (const auto& hook : std::span(group->hooks, group->hook_count))
        entries.push_back({hook.image, copy_hook(hook, owner)});
    for (const auto& patch : std::span(group->patches, group->patch_count)) {
        if (patch.size != sizeof(patch) || !patch.image || !patch.name || !*patch.name ||
            !patch.expected || !patch.replacement || !patch.byte_count)
            throw std::runtime_error(std::string(owner) + ": invalid byte patch descriptor");
        entries.push_back({patch.image, {patch.name, patch.rva,
            {patch.expected, patch.expected + patch.byte_count}, HookKind::bytes, nullptr, nullptr,
            patch.feature_id && *patch.feature_id ? std::string(patch.feature_id) : std::string(owner),
            std::string(owner), {patch.replacement, patch.replacement + patch.byte_count}}});
    }
    return entries;
}

std::vector<GroupEntry> copy_startup_group(const RONModBaseHookGroupV2* group, std::string_view owner) {
    if (!group || group->size != sizeof(*group) ||
        (group->flags & ~static_cast<std::uint32_t>(RONMODBASE_HOOK_GROUP_SHARE_IDENTICAL_BYTES)) ||
        (group->guard_count && !group->guards))
        throw std::runtime_error(std::string(owner) + ": invalid native group V2 descriptor");
    auto entries = copy_group(&group->writes, owner, group->guard_count != 0);
    if (entries.size() > UINT32_MAX - group->guard_count)
        throw std::runtime_error(std::string(owner) + ": native group V2 exceeds index range");
    entries.reserve(entries.size() + group->guard_count);
    for (auto& entry : entries)
        entry.request.allow_sharing = entry.request.kind == HookKind::bytes &&
            (group->flags & RONMODBASE_HOOK_GROUP_SHARE_IDENTICAL_BYTES) != 0;
    for (const auto& guard : std::span(group->guards, group->guard_count)) {
        if (guard.size != sizeof(guard) || !guard.image || !guard.name || !*guard.name ||
            !guard.expected || !guard.byte_count)
            throw std::runtime_error(std::string(owner) + ": invalid byte guard descriptor");
        entries.push_back({guard.image, {guard.name, guard.rva,
            {guard.expected, guard.expected + guard.byte_count}, HookKind::guard, nullptr, nullptr,
            guard.feature_id && *guard.feature_id ? std::string(guard.feature_id) : std::string(owner),
            std::string(owner), {}, true}});
    }
    return entries;
}

bool shares_byte_patch(const HookRequest& request, const HookRequest& owner) {
    return request.kind == HookKind::bytes && owner.kind == HookKind::bytes &&
        request.allow_sharing && owner.allow_sharing && request.rva == owner.rva &&
        request.expected == owner.expected && request.replacement == owner.replacement;
}

RONModBaseNativeHookV1 hook_record(const HookManager& manager, void* image, const HookRange& range,
                                    std::uint32_t flags) {
    RONModBaseNativeHookV1 entry{};
    entry.image = reinterpret_cast<std::uintptr_t>(image);
    entry.rva = range.start;
    entry.validated_length = range.length;
    entry.displaced_length = range.displaced;
    switch (range.kind) {
    case HookKind::inline_hook: entry.kind = RF_HOOK_INLINE; break;
    case HookKind::mid_hook: entry.kind = RF_HOOK_MID; break;
    case HookKind::bytes: entry.kind = RONMODBASE_HOOK_BYTES; break;
    case HookKind::guard: entry.kind = RONMODBASE_HOOK_GUARD; break;
    }
    entry.flags = flags;
    const auto copy = [&](auto& buffer, std::string_view value) {
        if (value.size() >= sizeof(buffer)) entry.flags |= RONMODBASE_HOOK_TEXT_TRUNCATED;
        std::memcpy(buffer, value.data(), std::min(value.size(), sizeof(buffer) - 1));
    };
    copy(entry.module, manager.binary_name());
    copy(entry.owner, range.owner);
    copy(entry.feature, range.feature_id);
    copy(entry.site, range.site);
    return entry;
}

struct ReleaseModule {
    void operator()(void* module) const noexcept { FreeLibrary(static_cast<HMODULE>(module)); }
};
using ModuleRef = std::unique_ptr<void, ReleaseModule>;

ModuleRef retain_image(void* image) {
    HMODULE module{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, static_cast<const wchar_t*>(image), &module))
        throw std::runtime_error("Hook plan target must be a loaded image base");
    ModuleRef reference(module);
    if (module != image) throw std::runtime_error("Hook plan target must be a loaded image base");
    return reference;
}

std::unique_ptr<HookManager> image_manager(HMODULE module) {
    const auto path = std::filesystem::path(module_path(module));
    MODULEINFO bounds{};
    if (!K32GetModuleInformation(GetCurrentProcess(), module, &bounds, sizeof(bounds)) ||
        bounds.lpBaseOfDll != module || !bounds.SizeOfImage)
        throw std::runtime_error("Cannot determine loaded image boundaries");
    return std::make_unique<HookManager>(module, bounds.SizeOfImage, utf8(path.filename().wstring()));
}
}

struct NativePlugins::State {
    struct Loaded {
        State& owner;
        std::string id;
        std::wstring path;
        std::string configuration;
        std::map<std::string, std::pair<std::string, std::string>, std::less<>> network_settings;
        std::wstring settings_manifest;
        std::string startup_values;
        std::set<std::string_view, std::less<>> required_features;
        bool networked{};
        bool active_required_id{};
        std::uint32_t workshop_package{};
        bool world_coordinate_capacity{};
        bool object_capacity{};
        bool unit_slot_room{};
        std::uint32_t territory_budget{};
        std::uint32_t ai_spy_ratio{};
        std::uint32_t caravan_capacity_multiplier{};
        bool city_capacity_enabled{};
        std::uint32_t ai_city_spacing_factor{};
        std::uint32_t ai_economy_divisor_cap{};
        bool ai_unit_planning_enabled{};
        std::array<std::uint32_t, 2> ai_training_values{};
        std::array<bool, 2> army_admission_rules{};
        bool army_targeting_enabled{};
        bool army_flanking_enabled{};
        bool ai_fixed_wing_autonomous_targeting{};
        std::vector<std::int32_t> ai_gather_point_filters;
        std::vector<std::int32_t> ai_aircraft_order_filters;
        std::uint32_t commerce_ceiling{};
        std::uint32_t embark_radius{};
        std::uint32_t embark_retry{};
        bool object_lifetimes{};
        std::uint32_t unit_soft_collision{};
        std::uint32_t selection_overflow{};
        std::vector<std::uint32_t> boat_collision_types;
        std::vector<std::uint32_t> garrison_keys;
        bool unit_exit_placement{};
        std::uint32_t river_search_budget{};
        bool path_tree_cache{};
        std::uint32_t block_search_budget{};
        std::uint32_t tile_search_budget{};
        bool path_search_quota{};
        bool unit_path_slices{};
        bool army_mustering{};
        bool caravan_search_budget{};
        bool caravan_search_resumes{};
        std::uint32_t integer_random_mapping{};
        bool wide_region_candidates{};
        bool weighted_region_choice{};
        bool edge_canal_guard{};
        bool large_world_resource_assignment{};
        bool fast_mountain_placement{};
        bool coast_any_fertile{};
        bool world_generator{};
        std::uint32_t generated_ground{};
        bool gather_edge_refresh{};
        std::map<std::string, world_generation::ForestFilter> forest_filters;
        std::set<std::string> oil_policy_names;
        std::set<std::string> terrain_neighbor_tilesets;
        bool city_capture_subscribed{};
        bool city_capture_refusal_subscribed{};
        bool city_capture_policy{};
        bool assimilation_upgrade_policy{};
        bool observes_building_completed{};
        bool construction_subscribed{};
        bool unit_training_subscribed{};
        bool construction_diagnostic_subscribed{};
        std::uint32_t placement_sources{};
        bool construction_policy{};
        bool construction_work_subscribed{};
        bool construction_work_policy{};
        bool economy_subscribed{};
        bool income_policy{};
        bool queue_policy{};
        bool simulation_frame_subscribed{};
        bool command_packages_subscribed{};
        std::uint32_t simulation_state_version{};
        std::uint32_t simulation_state_length{};
        struct NamedState {
            std::string name;
            std::uint32_t version;
            std::uint32_t length;
        };
        std::vector<NamedState> named_simulation_states;
        bool host_virtual_address_space{};
        HMODULE library{};
        const RoNFixesPluginV1* descriptor{};
        const RONModBaseSettingsEditorV1* settings_editor{};
        bool has_settings{};
        bool packaged{}, prepared{}, submitting{}, rejected{}, subscribing{};
        Loaded(State& state, std::string name, bool builtin)
            : owner(state), id(std::move(name)), packaged(builtin) {}
        ~Loaded() { if (library) FreeLibrary(library); }
    };
    struct Image {
        void* base{};
        ModuleRef retained;
        std::unique_ptr<HookManager> manager;
        std::vector<HookRequest> plans;
        mutable std::string startup_conflicts;
    };
    std::wstring game, profile, builtins, log_path;
    std::uintptr_t restart_mapping{}, artifact_mapping{};
    const Config* config{};
    const FeatureSnapshot* preparing_features{};
    std::vector<std::unique_ptr<Loaded>> plugins;
    std::map<std::string_view, Loaded*, std::less<>> feature_owners;
    std::vector<Image> images;
    std::mutex late_mutex;
    ContextDispatch contexts;
    RendererModuleDispatch renderer_modules;
    XmlPathDispatch xml_paths;
    TooltipValues tooltip_values;
    std::array<Loaded*, 256> replay_command_owners{};
    std::vector<host_commands::Registration> replay_commands;
    bool replay_reader_queued{};
    void* replay_reader_image{};
    bool replay_recorder_queued{};
    map_size_profiles::Claims map_size_claims;
    bool map_size_random_guarded{};
    map_size_profiles::Dispatch map_size_dispatch;
    void* map_size_image{};
    bool map_size_labels{};
    bool native_load_result_queued{};
    object_capacity::Claims object_capacity_claims;
    object_capacity::FreshInitialization object_capacity_dispatch;
    void* object_capacity_image{};
    bool population_summary_label{};
    bool xml_path_queued{};
    bool xml_exact_queued{};
    bool tileset_textures_queued{};
    CityCaptureDispatch city_capture;
    AssimilationUpgradeDispatch assimilation_upgrade;
    void* assimilation_upgrade_image{};
    bool city_capture_queued{};
    bool city_capture_veto_queued{};
    BuildingDispatch buildings;
    bool unit_training_queued{};
    bool building_completed_queued{};
    bool construction_check_queued{};
    std::uint32_t placement_sources{};
    PlacementChecks placement_checks;
    bool construction_work_queued{};
    EconomyDispatch economy;
    bool income_queued{};
    bool queue_work_queued{};
    CommandPackageDispatch command_packages;
    bool solo_checksum_queued{};
    void* command_package_image{};
    SimulationDispatch simulation;
    bool simulation_frame_queued{};
    std::uint32_t gather_edge_interval{};
    std::string_view gather_edge_owner;
    SimulationStateDispatch simulation_state;
    bool simulation_state_queued{};
    std::unique_ptr<automatic_script_runtime::Runtime> automatic_bhs;
    bool native_data_requirements_queued{};
    bool native_data_requirements_requested{};
    bool host_virtual_address_space_queued{};
    bool object_lifetimes_queued{};
    bool command_turn_queued{};
    bool group_append_queued{};
    bool command_append_queued{};
    bool command_decoder_queued{};
    bool command_feedback_queued{};
    bool command_capture_queued{};
    selection_orders_service::Dispatch native_group_order_turn;
    std::uint32_t selection_overflow{};
    std::string_view selection_overflow_owner;
    bool named_selection_spells_queued{};
    bool named_selection_area_spell_queued{};
    bool selection_group_spells_queued{};
    bool simulation_work_queued{};
    bool simulation_recovery_queued{};
    std::uint32_t world_coordinate_floor{};
    bool unit_slot_room{};
    bool unit_slot_carrier_queue{};
    bool unit_slot_building_queue{};
    void* unit_slot_notifications_image{};
    bool stock_scenario_export{};
    std::uint32_t territory_budget{};
    std::uint32_t ai_spy_ratio{};
    std::string_view ai_spy_ratio_owner;
    std::uint32_t caravan_capacity_multiplier{};
    std::string_view caravan_capacity_owner;
    city_capacity::Table city_capacity_table{};
    std::string_view city_capacity_owner;
    std::uint32_t ai_city_spacing_factor{};
    std::string_view ai_city_spacing_owner;
    std::uint32_t ai_economy_divisor_cap{};
    std::string_view ai_economy_divisor_owner;
    std::optional<RONModBaseAiUnitPlanningLimitsV1> ai_unit_planning_limits;
    std::string_view ai_unit_planning_owner;
    std::array<std::uint32_t, 2> ai_training_values{};
    std::array<std::string_view, 2> ai_training_owners{};
    std::array<std::string_view, 2> army_admission_owners{};
    std::optional<RONModBaseArmyTargetingSettingsV1> army_targeting_settings;
    std::string_view army_targeting_owner;
    std::string_view army_flanking_owner;
    bool autonomous_targeting_queued{};
    bool ai_gather_point_filter_queued{};
    bool ai_aircraft_order_filter_queued{};
    std::string army_flanking_configuration;
    std::uint32_t commerce_ceiling{};
    std::string_view commerce_ceiling_owner;
    std::uint32_t embark_radius{};
    std::string_view embark_radius_owner;
    std::uint32_t embark_retry{};
    std::string_view embark_retry_owner;
    void* embark_image{};
    std::uint32_t unit_soft_collision{};
    std::string_view unit_soft_collision_owner;
    std::vector<boat_collision::Rule> boat_collision_rules;
    std::vector<garrison_rules::Rule> garrison_rules;
    std::uintptr_t garrison_image{};
    bool garrison_ejection_queued{};
    std::uintptr_t air_garrison_image{};
    std::uint32_t air_garrison_aircraft{};
    std::string_view air_garrison_owner;
    std::string_view unit_exit_placement_owner;
    unit_exit_placement::Placement unit_exit_placement;
    RiverSearch river_search;
    std::uint32_t river_search_budget{};
    std::string_view river_search_owner;
    struct SearchBudgetClaim { std::uint32_t multiplier{}; std::string_view owner; };
    PathTreeCache path_tree_cache;
    bool path_tree_cache_queued{};
    SearchBudgetClaim block_search_budget;
    SearchBudgetClaim tile_search_budget;
    SearchBudgetClaim quota_search_budget;
    std::uint32_t quota_grants{};
    std::optional<path_search_budget::FrameQuota> path_search_quota;
    std::optional<caravan_search_budget::FrameBudget> caravan_search_budget;
    std::uint32_t caravan_allowance{};
    std::uint32_t caravan_minimum{};
    std::string_view caravan_budget_owner;
    RONModBaseCaravanSearchResumesClaimV1 caravan_search_resumes{};
    RONModBaseUnitPathSlicesClaimV1 unit_path_slices{};
    RONModBaseArmyMusteringClaimV1 army_mustering{};
    std::uint32_t integer_random_mapping{};
    std::optional<std::uint8_t> territory_border_opacity;
    std::optional<float> territory_border_width;
    std::string_view territory_border_width_owner;
    std::string_view territory_border_owner;
    bool wide_border_cleanup{};
    bool wide_border_geometry{};
    bool wide_border_morph{};
    bool wide_border_cache{};
    bool terrain_picking{};
    bool smoke_underlay_guard{};
    bool coast_any_fertile{};
    bool rectangular_terrain_surface{};
    bool flat_minimap_mountains{};
    std::uint32_t nuke_screen_effects_policy{};
    std::string_view nuke_screen_effects_owner;
    std::uint32_t audio_backend{};
    std::string_view audio_backend_owner;
    bool minimap_drag_center{};
    void* local_map_render_image{};
    void* local_colored_pings_image{};
    minimap_drag::Dispatch local_map_render;
    bool minimap_zoom_projection{};
    bool minimap_box_selection{};
    bool minimap_lifecycle{};
    std::uint32_t minimap_zoom_limit{};
    std::string minimap_zoom_owner;
    std::uint32_t minimap_blip_budget{};
    std::string minimap_blip_budget_owner;
    bool minimap_blip_filter{};
    minimap_blip_filter::Dispatch minimap_categories;
    void* minimap_categories_image{};
    bool minimap_marker_observation{};
    void* minimap_controls_image{};
    bool minimap_floating_controls{};
    map_target_input::Dispatch map_targets;
    void* map_targets_image{};
    bool map_targets_native_queued{};
    bool fast_mountain_placement{};
    TerrainTransitionBudget terrain_transition;
    world_generation::Dispatch world_generation;
    Loaded* world_generator_owner{};
    RONModBaseWorldGeneratorV1 world_generator{};
    void* world_generator_image{};
    std::uint32_t generated_ground{};
    world_generation::ForestFilters forest_filters;
    bool forest_filter_queued{};
    std::map<std::wstring, Loaded*, std::less<>> oil_policy_owners;
    world_generation::OilPolicies oil_policies;
    terrain_blends::NeighborBlend terrain_neighbor_blend;
    tree_visuals::Dispatch tree_visuals;
    std::map<std::wstring, Loaded*, std::less<>> tree_visual_owners;
    void* tree_visual_image{};
    void* terrain_neighbor_blend_image{};
    MountainPointIndices mountain_points;
    void* wide_mountain_point_image{};
    std::optional<std::uint32_t> terrain_transition_limit;
    std::string_view terrain_transition_owner;
    std::atomic<bool> running{};

    ~State() {
        if (automatic_bhs) automatic_bhs->unbind();
        // Trampolines and their output slots are owned by still-loaded plugins.
        while (!images.empty()) images.pop_back();
        if (group_append_queued || command_append_queued) group_append::unbind();
        for (auto it = plugins.rbegin(); it != plugins.rend(); ++it)
            if ((*it)->prepared && (*it)->descriptor->abort) (*it)->descriptor->abort();
    }

    void mark_group_append_queued(void* image) noexcept {
        if (group_append_queued) return;
        group_append::bind(reinterpret_cast<std::uintptr_t>(image));
        group_append_queued = true;
    }

    void mark_command_append_queued(void* image) noexcept {
        if (command_append_queued) return;
        group_append::bind_command(reinterpret_cast<std::uintptr_t>(image));
        command_append_queued = true;
    }

    Image& image_for(void* base) {
        const auto it = std::ranges::find(images, base, &Image::base);
        if (it != images.end()) return *it;
        auto retained = retain_image(base);
        auto manager = image_manager(static_cast<HMODULE>(retained.get()));
        return images.emplace_back(Image{base, std::move(retained), std::move(manager), {}});
    }

    static std::uint32_t __stdcall subscribe_context(void* context, const RONModBaseContextSubscriptionV1* spec) noexcept {
        auto& plugin = *static_cast<Loaded*>(context);
        if (!plugin.subscribing) return RONMODBASE_CONTEXT_UNAVAILABLE;
        try { return plugin.owner.contexts.subscribe(plugin.id, spec); }
        catch (...) { return RONMODBASE_CONTEXT_INTERNAL_ERROR; }
    }

    static std::uint32_t __stdcall enable_context(void* context, const char* id, std::uint32_t enabled) noexcept {
        auto& plugin = *static_cast<Loaded*>(context);
        if (!id || enabled > 1) return RONMODBASE_CONTEXT_INVALID_ARGUMENT;
        if (!plugin.owner.running.load(std::memory_order_acquire)) return RONMODBASE_CONTEXT_UNAVAILABLE;
        try { return plugin.owner.contexts.set_enabled(plugin.id, id, enabled != 0); }
        catch (...) { return RONMODBASE_CONTEXT_INTERNAL_ERROR; }
    }

    static std::uint32_t __stdcall submit(void* context, const RoNFixesHookV1* hook) noexcept {
        auto& plugin = *static_cast<Loaded*>(context);
        try {
            if (!plugin.submitting || !hook)
                throw std::runtime_error(plugin.id + ": startup hooks must be submitted in prepare");
            auto request = copy_hook(*hook, plugin.id);
            plugin.owner.image_for(hook->image).plans.push_back(std::move(request));
            return 0;
        } catch (const std::exception& e) {
            plugin.rejected = true;
            runtime_event(e.what());
        } catch (...) { plugin.rejected = true; }
        return 1;
    }

    static std::uint32_t report_conflict(const Image& image, const HookRange& range,
                                         const HookRequest& request, std::uint32_t index,
                                         RONModBaseHookConflictV1* conflict, std::uint32_t flags) {
        if (conflict) *conflict = {index, hook_record(*image.manager, image.base, range, flags)};
        try {
            const auto detail = std::format("Hook group refused: {} / {} / {} overlaps {} / {} / {} in {} at RVA 0x{:X}",
                request.owner, request.feature_id, request.name, range.owner, range.feature_id, range.site,
                image.manager->binary_name(), std::max(request.rva, range.start));
            runtime_event(detail);
            if (flags == RONMODBASE_HOOK_PLANNED && image.startup_conflicts.size() + detail.size() < 8192)
                image.startup_conflicts += detail + "\r\n";
        } catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }

    template<typename Copy>
    static std::uint32_t submit_startup_group(void* context, Copy copy, RONModBaseHookConflictV1* conflict) noexcept {
        auto& plugin = *static_cast<Loaded*>(context);
        auto& state = plugin.owner;
        if (!plugin.submitting) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
        struct ImageDiscovery {
            std::vector<Image>& images;
            std::size_t before;
            bool committed{};
            ~ImageDiscovery() {
                if (!committed) while (images.size() > before) images.pop_back();
            }
        } discovery{state.images, state.images.size()};
        try {
            auto entries = copy(plugin.id);
            // Complete image discovery first so vector growth cannot invalidate the targets.
            for (const auto& entry : entries) state.image_for(entry.image);
            std::map<Image*, std::vector<HookRequest>> pending;
            std::set<void**> slots;
            for (const auto& image : state.images)
                for (const auto& plan : image.plans)
                    if (plan.original_out) slots.insert(plan.original_out);
            for (std::uint32_t i = 0; i < entries.size(); ++i) {
                auto& image = state.image_for(entries[i].image);
                auto& request = entries[i].request;
                bool borrowed = false;
                for (const auto& plan : image.plans) {
                    if (!ranges_overlap(request.rva, request.expected.size(), plan.rva, plan.expected.size()))
                        continue;
                    if (request.kind == HookKind::guard && request.allow_sharing &&
                        plan.kind == HookKind::guard && plan.allow_sharing &&
                        compatible_byte_guards(request.rva, request.expected, plan.rva, plan.expected))
                        continue;
                    if (shares_byte_patch(request, plan)) {
                        borrowed = true;
                        continue;
                    }
                    const HookRange range{"", plan.rva, static_cast<std::uint32_t>(plan.expected.size()),
                        plan.name, plan.feature_id, plan.owner, plan.kind, 0};
                    return report_conflict(image, range, request, i, conflict, RONMODBASE_HOOK_PLANNED);
                }
                if (borrowed) continue;
                if (request.original_out && !slots.insert(request.original_out).second)
                    throw std::runtime_error(plugin.id + ": original trampoline receiver used twice");
                pending[&image].push_back(std::move(request));
            }
            // Validate and reserve every destination before publishing any group's claims.
            for (auto& [image, plans] : pending) {
                image->manager->validate(plans);
                image->plans.reserve(image->plans.size() + plans.size());
            }
            for (auto& [image, plans] : pending)
                for (auto& plan : plans) image->plans.push_back(std::move(plan));
            discovery.committed = true;
            return RONMODBASE_HOOK_GROUP_OK;
        } catch (const std::exception& e) { runtime_event(e.what()); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_REFUSED;
    }

    static std::uint32_t __stdcall try_submit_group(void* context, const RONModBaseHookGroupV1* group,
        RONModBaseHookConflictV1* conflict) noexcept {
        return submit_startup_group(context, [&](auto owner) { return copy_group(group, owner); }, conflict);
    }

    static std::uint32_t __stdcall try_submit_group_v2(void* context, const RONModBaseHookGroupV2* group,
        RONModBaseHookConflictV1* conflict) noexcept {
        return submit_startup_group(context, [&](auto owner) { return copy_startup_group(group, owner); }, conflict);
    }

    static std::uint32_t install_late_group(void* context, const RONModBaseHookGroupV1* group,
        RONModBaseHookConflictV1* conflict, bool report) noexcept {
        auto& plugin = *static_cast<Loaded*>(context);
        auto& state = plugin.owner;
        if (!state.running.load(std::memory_order_acquire)) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
        try {
            auto entries = copy_group(group, plugin.id);
            const auto base = entries.front().image;
            std::vector<HookRequest> plans;
            plans.reserve(entries.size());
            for (auto& entry : entries) {
                if (entry.image != base) throw std::runtime_error("Late group must use one image");
                plans.push_back(std::move(entry.request));
            }
            std::scoped_lock lock(state.late_mutex);
            const bool new_image = std::ranges::find(state.images, base, &Image::base) == state.images.end();
            auto& target = state.image_for(base);
            try {
                if (report) {
                    for (std::uint32_t i = 0; i < plans.size(); ++i) {
                        const auto& plan = plans[i];
                        const auto overlaps = target.manager->overlapping(plan.rva,
                            static_cast<std::uint32_t>(plan.expected.size()));
                        if (overlaps.empty()) continue;
                        const auto& range = overlaps.front();
                        const auto flags = range.module == "startup plugins" ? 0u : unsigned(RONMODBASE_HOOK_LATE);
                        return report_conflict(target, range, plan, i, conflict, flags);
                    }
                }
                if (report) target.manager->install_additional(plugin.id, plans);
                else target.manager->install(plugin.id, plans);
                if (report) {
                    try {
                        for (const auto& plan : plans)
                            runtime_event(std::format("Late patch active: {} / {} / {} in {} at RVA 0x{:X}",
                                plan.owner, plan.feature_id, plan.name, target.manager->binary_name(), plan.rva));
                    } catch (...) {}
                }
            } catch (...) {
                if (new_image && !target.manager->count())
                    std::erase_if(state.images, [base](const auto& image) { return image.base == base; });
                throw;
            }
            return RONMODBASE_HOOK_GROUP_OK;
        } catch (const std::exception& e) { runtime_event(e.what()); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_REFUSED;
    }

    static std::uint32_t __stdcall install_late(void* context, const RoNFixesHookV1* hooks,
        std::uint32_t count) noexcept {
        const RONModBaseHookGroupV1 group{sizeof(group), hooks, count, nullptr, 0};
        return install_late_group(context, &group, nullptr, false) != RONMODBASE_HOOK_GROUP_OK;
    }

    static std::uint32_t __stdcall try_install_late_group(void* context, const RONModBaseHookGroupV1* group,
        RONModBaseHookConflictV1* conflict) noexcept {
        return install_late_group(context, group, conflict, true);
    }

    static std::uint32_t __stdcall remove_late(void* context, void* base) noexcept {
        auto& plugin = *static_cast<Loaded*>(context);
        auto& state = plugin.owner;
        if (!state.running.load(std::memory_order_acquire) || !base) return 1;
        try {
            std::scoped_lock lock(state.late_mutex);
            const auto it = std::ranges::find(state.images, base, &Image::base);
            if (it == state.images.end()) return 1;
            if (!it->manager->remove(plugin.id)) return 1;
            if (!it->manager->count()) state.images.erase(it);
            return 0;
        } catch (const std::exception& e) { runtime_event(e.what()); }
        catch (...) {}
        return 1;
    }

    static std::uint32_t __stdcall feature_enabled(void* context, const char* id) noexcept {
        const auto& plugin = *static_cast<Loaded*>(context);
        if (id && plugin.id == "mod_content" && std::string_view(id) == RONMODBASE_NATIVE_DATA_REQUIREMENTS_V1_FEATURE)
            return plugin.owner.native_data_requirements_requested;
        if (id && plugin.packaged && plugin.id == "mod_content" && std::string_view(id) == mods::replay_observation_feature)
            return 1;
        const auto* config = plugin.owner.config;
        return config && id && config->enabled(id) ? 1u : 0u;
    }

    void read_network_modes(Loaded& plugin) {
        const auto describe = reinterpret_cast<RoNFixesGetPluginNetworkModeV1Fn>(
            GetProcAddress(plugin.library, RONFIXES_PLUGIN_NETWORK_MODE_V1_EXPORT));
        const auto register_mode = [&](std::string_view id) {
            if (id == plugin.id) return;
            const auto mode = describe ? describe(id.data()) : plugin.descriptor->network_mode;
            if (mode == RF_NETWORK_REQUIRED) plugin.required_features.emplace(id);
            else if (mode != RF_NETWORK_LOCAL)
                throw std::runtime_error(plugin.id + ": invalid network mode for " + std::string(id));
        };
        if (plugin.packaged) {
            for (const auto id : features)
                if (fix_plugin(id) == plugin.id) register_mode(id);
            if (plugin.id == "mod_content" && native_data_requirements_requested)
                register_mode(RONMODBASE_NATIVE_DATA_REQUIREMENTS_V1_FEATURE);
        } else if (const auto ids = plugin.descriptor->features) {
            for (auto next = ids; *next; ++next) register_mode(*next);
        }
    }

    void report_fixed_search_budgets(RONModBasePathSearchBudgetClaimV1& claim) const {
        claim = {};
        claim.block_multiplier = block_search_budget.multiplier;
        claim.tile_multiplier = tile_search_budget.multiplier;
        if (block_search_budget.multiplier)
            block_search_budget.owner.copy(claim.block_owner, sizeof(claim.block_owner) - 1);
        if (tile_search_budget.multiplier)
            tile_search_budget.owner.copy(claim.tile_owner, sizeof(claim.tile_owner) - 1);
    }

    std::vector<HookRequest> lifetime_plans(std::uintptr_t base) {
        if (object_lifetimes_queued) return {};
        const auto observer = object_lifetimes::plans();
        std::vector<HookRequest> plans(observer.begin(), observer.end());
        auto start = object_lifetimes::world_start_plans(base);
        std::ranges::move(start, std::back_inserter(plans));
        if (!simulation_state_queued) {
            auto state_plans = simulation_state.plans(base);
            std::ranges::move(state_plans, std::back_inserter(plans));
        }
        return plans;
    }

    void enable_lifetimes() {
        if (object_lifetimes_queued) return;
        simulation_state.enable_object_lifetimes(object_lifetimes::live_state(),
            SimulationStateDispatch::LifetimeCheckpoints::optional);
        simulation_state_queued = true;
        object_lifetimes_queued = true;
    }

    std::vector<HookRequest> xml_path_plans(bool exact, bool textures) const {
        std::vector<HookRequest> plans;
        if (!xml_path_queued) plans.push_back(XmlPathDispatch::plan());
        if (exact && !xml_exact_queued) plans.push_back(XmlPathDispatch::exact_plan());
        if (textures && !tileset_textures_queued) plans.push_back(XmlPathDispatch::texture_plan());
        return plans;
    }

    void mark_xml_path_queued(bool exact, bool textures) noexcept {
        xml_path_queued = true;
        xml_exact_queued |= exact;
        tileset_textures_queued |= textures;
    }

    std::vector<HookRequest> replay_plans(std::uintptr_t base, replay_playback::CurrentSession session,
                                         bool include_recording) {
        std::vector<HookRequest> result;
        if (!replay_reader_queued) result = replay_playback::plans(base, session, {});
        if (include_recording && !replay_recorder_queued) {
            auto recording = replay_recording::reserve_plans(base, session);
            std::ranges::move(recording, std::back_inserter(result));
        }
        return result;
    }

    void mark_replay_queued(bool includes_recording, void* image) noexcept {
        replay_reader_queued = true;
        replay_reader_image = image;
        replay_recorder_queued |= includes_recording;
    }

    void update_network_inventory(const FeatureSnapshot* installed = nullptr) {
        for (auto& entry : plugins) {
            auto& plugin = *entry;
            plugin.configuration.clear();
            const auto enabled = [&](std::string_view id) {
                if (!installed) return config->enabled(id);
                const auto status = installed->status(id);
                return status == RF_FEATURE_ACTIVE || status == RF_FEATURE_ACTIVE_VIA_BUNDLE;
            };
            // Only a published snapshot may satisfy a data prerequisite. A requested
            // feature can still lose its hook group or decline activation.
            plugin.active_required_id = installed && plugin.descriptor->network_mode == RF_NETWORK_REQUIRED &&
                enabled(plugin.id);
            for (const auto id : plugin.required_features) {
                if (!enabled(id)) continue;
                plugin.configuration.append(id);
                plugin.configuration.push_back('\n');
            }
            for (const auto& [id, setting] : plugin.network_settings) {
                const auto& [feature, value] = setting;
                if (feature.empty() || enabled(feature)) plugin.configuration.append("setting:" + id + "=" + value + "\n");
            }
            plugin.configuration.append(xml_paths.fingerprint(plugin.id));
            if (plugin.object_lifetimes) plugin.configuration.append("engine:object_lifetimes=v1/optional\n");
            if (plugin.host_virtual_address_space) plugin.configuration.append("engine:host_virtual_address_space=v1\n");
            if (plugin.city_capture_policy) plugin.configuration.append("engine:city_capture_policy\n");
            if (plugin.assimilation_upgrade_policy) plugin.configuration.append("engine:assimilation_upgrade_policy\n");
            if (plugin.construction_policy) plugin.configuration.append("engine:construction_check_policy\n");
            if (plugin.construction_work_policy) plugin.configuration.append("engine:construction_work_policy\n");
            if (plugin.income_policy) plugin.configuration.append("engine:leader_income_policy\n");
            if (plugin.queue_policy) plugin.configuration.append("engine:queue_work_policy\n");
            if (plugin.simulation_state_version) {
                plugin.configuration.append("engine:simulation_state=" + std::to_string(plugin.simulation_state_version) +
                    "," + std::to_string(plugin.simulation_state_length) + "\n");
            }
            std::ranges::sort(plugin.named_simulation_states, {}, &Loaded::NamedState::name);
            for (const auto& saved : plugin.named_simulation_states) {
                plugin.configuration.append("engine:simulation_state/" + saved.name + "=" +
                    std::to_string(saved.version) + "," + std::to_string(saved.length) + "\n");
            }
            if (plugin.unit_slot_room) {
                plugin.configuration.append("engine:unit_slot_room=2\n");
                if (unit_slot_carrier_queue) plugin.configuration.append("engine:unit_slot_carrier_queue=1\n");
                if (unit_slot_building_queue) plugin.configuration.append("engine:unit_slot_building_queue=1\n");
            }
            plugin.configuration += map_size_claims.fingerprint(plugin.id);
            if (plugin.object_capacity) plugin.configuration += object_capacity_claims.fingerprint();
            if (plugin.world_coordinate_capacity)
                plugin.configuration.append("engine:world_coordinate_floor=" +
                    std::to_string(world_coordinate_floor) + "\n");
            if (plugin.territory_budget)
                plugin.configuration.append("engine:territory_update_budget=" +
                    std::to_string(plugin.territory_budget) + "\n");
            if (plugin.embark_radius)
                plugin.configuration.append("engine:embark_search_radius=" + std::to_string(plugin.embark_radius) + "\n");
            if (plugin.embark_retry)
                plugin.configuration.append("engine:embark_retry_frames=" + std::to_string(plugin.embark_retry) + "\n");
            if (plugin.unit_soft_collision)
                plugin.configuration.append("engine:unit_soft_collision=" + std::to_string(plugin.unit_soft_collision) + "\n");
            if (plugin.selection_overflow)
                plugin.configuration.append("engine:selection_overflow=" + std::to_string(plugin.selection_overflow) + "\n");
            for (std::size_t index = 0; index < boat_collision_rules.size(); ++index) {
                const auto& rule = boat_collision_rules[index];
                if (std::ranges::contains(plugin.boat_collision_types, rule.type))
                    plugin.configuration.append(std::format("engine:boat_collision_rule=v1/{}/{}/{}\n",
                                                             index, rule.type, rule.behavior));
            }
            for (const auto& rule : garrison_rules) {
                if (std::ranges::contains(plugin.garrison_keys, rf::garrison_rules::key(rule.building, rule.domain)))
                    plugin.configuration.append(std::format("engine:garrison_rule=v1/{}/{}/{}\n",
                                                             rule.building, rule.domain, rule.behavior));
            }
            if (plugin.unit_exit_placement)
                plugin.configuration.append("engine:unit_exit_placement_v1=" +
                    std::to_string(unit_exit_placement.radius) + "\n");
            if (plugin.commerce_ceiling)
                plugin.configuration.append("engine:commerce_rate_ceiling=" + std::to_string(plugin.commerce_ceiling) + "\n");
            if (plugin.ai_spy_ratio)
                plugin.configuration.append("engine:ai_spy_production_ratio=" + std::to_string(plugin.ai_spy_ratio) + "\n");
            if (plugin.caravan_capacity_multiplier)
                plugin.configuration.append("engine:caravan_capacity_multiplier=" +
                    std::to_string(plugin.caravan_capacity_multiplier) + "\n");
            if (plugin.ai_city_spacing_factor)
                plugin.configuration.append("engine:ai_city_spacing=" +
                    std::to_string(plugin.ai_city_spacing_factor) + "\n");
            if (plugin.ai_economy_divisor_cap)
                plugin.configuration.append("engine:ai_economy_divisor_cap=" +
                    std::to_string(plugin.ai_economy_divisor_cap) + "\n");
            if (plugin.ai_unit_planning_enabled)
                plugin.configuration.append("engine:ai_unit_planning_limits=" +
                    std::to_string(ai_unit_planning_limits->base) + ":" +
                    std::to_string(ai_unit_planning_limits->per_city_slot) + "\n");
            if (const auto value = plugin.ai_training_values[RONMODBASE_AI_TRAINER_COUNT_MULTIPLIER])
                plugin.configuration.append("engine:ai_training_facility_multiplier=" + std::to_string(value) + "\n");
            if (const auto value = plugin.ai_training_values[RONMODBASE_AI_TRAINING_BATCH_SIZE])
                plugin.configuration.append("engine:ai_training_batch_limit=" + std::to_string(value) + "\n");
            for (const auto line : plugin.ai_aircraft_order_filters)
                plugin.configuration.append("engine:ai_aircraft_order_filter=" + std::to_string(line) + "\n");
            for (const auto type : plugin.ai_gather_point_filters)
                plugin.configuration.append("engine:ai_gather_point_filter=" + std::to_string(type) + "\n");
            if (plugin.ai_fixed_wing_autonomous_targeting)
                plugin.configuration.append("engine:ai_fixed_wing_autonomous_targeting\n");
            if (plugin.army_flanking_enabled) plugin.configuration.append(army_flanking_configuration);
            if (plugin.army_targeting_enabled)
                plugin.configuration.append("engine:army_target_coordination=" +
                    std::to_string(army_targeting_settings->radius_tiles) + ":" +
                    std::to_string(army_targeting_settings->flags) + "\n");
            if (plugin.army_admission_rules[RONMODBASE_ARMY_ADMISSION_EXCLUDE_FIXED_WING])
                plugin.configuration.append("engine:army_admission_fixed_wing\n");
            if (plugin.army_admission_rules[RONMODBASE_ARMY_ADMISSION_LOCAL_GATHERING_ONLY])
                plugin.configuration.append("engine:army_admission_local_gathering\n");
            if (plugin.city_capacity_enabled) {
                plugin.configuration.append("engine:city_capacity_by_civics=");
                for (const auto base : city_capacity_table) {
                    plugin.configuration.append(std::to_string(base));
                    plugin.configuration.push_back(',');
                }
                plugin.configuration.back() = '\n';
            }
            if (plugin.river_search_budget)
                plugin.configuration.append("engine:river_search_budget=" +
                    std::to_string(plugin.river_search_budget) + "\n");
            if (plugin.path_tree_cache) plugin.configuration.append("engine:path_tree_cache_v1\n");
            if (plugin.block_search_budget)
                plugin.configuration.append("engine:block_search_budget=" + std::to_string(plugin.block_search_budget) + "\n");
            if (plugin.tile_search_budget)
                plugin.configuration.append("engine:tile_search_budget=" + std::to_string(plugin.tile_search_budget) + "\n");
            if (plugin.path_search_quota)
                plugin.configuration.append("engine:path_search_quota=v1/" +
                    std::to_string(quota_search_budget.multiplier) + "/" + std::to_string(quota_grants) + "\n");
            if (plugin.army_mustering)
                plugin.configuration.append("engine:army_mustering=v1/" +
                    std::to_string(army_mustering.population_per_unit) + "/" +
                    std::to_string(army_mustering.maximum_units) + "\n");
            if (plugin.unit_path_slices)
                plugin.configuration.append("engine:unit_path_slices=v1/" +
                    std::to_string(unit_path_slices.allowance_per_frame) + "\n");
            if (plugin.caravan_search_budget)
                plugin.configuration.append("engine:caravan_search_budget=v1/" +
                    std::to_string(caravan_allowance) + "/" + std::to_string(caravan_minimum) + "\n");
            if (plugin.caravan_search_resumes)
                plugin.configuration.append("engine:caravan_search_resumes=v1/" +
                    std::to_string(caravan_search_resumes.attempts_per_frame) + "/" +
                    std::to_string(caravan_search_resumes.tracked_searches) + "/" +
                    std::to_string(caravan_search_resumes.idle_frames) + "\n");
            if (plugin.integer_random_mapping)
                plugin.configuration.append("engine:integer_random_mapping=" +
                    std::to_string(plugin.integer_random_mapping) + "\n");
            if (plugin.wide_region_candidates)
                plugin.configuration.append("engine:wide_region_candidates=v1\n");
            if (plugin.weighted_region_choice)
                plugin.configuration.append("engine:weighted_region_choice=v1\n");
            if (plugin.edge_canal_guard) plugin.configuration.append("engine:edge_canal_guard=v1\n");
            if (plugin.large_world_resource_assignment)
                plugin.configuration.append("engine:large_world_resource_assignment=v1\n");
            if (plugin.fast_mountain_placement) plugin.configuration.append("engine:fast_mountain_placement\n");
            if (plugin.coast_any_fertile) plugin.configuration.append("engine:terrain_blend=coast_any_fertile\n");
            if (plugin.world_generator) plugin.configuration.append("engine:world_generator=new_world/v1\n");
            if (plugin.gather_edge_refresh)
                plugin.configuration.append("engine:gather_edge_refresh=v1/" + std::to_string(gather_edge_interval) + "\n");
            if (plugin.generated_ground & RONMODBASE_GENERATED_GROUND_COAST)
                plugin.configuration.append("engine:generated_coast_ground\n");
            if (plugin.generated_ground & RONMODBASE_GENERATED_GROUND_RIVER)
                plugin.configuration.append("engine:generated_river_ground\n");
            if (plugin.generated_ground & RONMODBASE_GENERATED_GROUND_PRESERVE_BEACH)
                plugin.configuration.append("engine:preserve_generated_beach\n");
            if (plugin.generated_ground & RONMODBASE_GENERATED_GROUND_PRESERVE_FOOTPRINT)
                plugin.configuration.append("engine:preserve_generated_footprint\n");
            if (plugin.generated_ground & RONMODBASE_GENERATED_GROUND_PERSIST)
                plugin.configuration.append("engine:generated_ground_checkpoint=v1\n");
            if (plugin.generated_ground & RONMODBASE_GENERATED_GROUND_CLEAR_HIDDEN_TREES)
                plugin.configuration.append("engine:generated_hidden_tree_cleanup\n");
            if (plugin.generated_ground & RONMODBASE_GENERATED_GROUND_CLEAR_ORPHANED_FOREST_BLOCKS)
                plugin.configuration.append("engine:generated_orphaned_forest_cleanup\n");
            if (plugin.generated_ground & RONMODBASE_GENERATED_GROUND_CLEAR_ROCK_TREES)
                plugin.configuration.append("engine:generated_rock_tree_cleanup=v1\n");
            for (const auto& [tileset, filter] : plugin.forest_filters) {
                for (std::size_t subtype = 0; subtype < filter.size() * 8; ++subtype)
                    if (filter[subtype >> 3] & (1u << (subtype & 7)))
                        plugin.configuration.append("engine:generated_forest_exclude=" + std::to_string(subtype) +
                                                    "/" + tileset + "\n");
            }
            for (const auto& tileset : plugin.oil_policy_names)
                plugin.configuration.append("engine:generated_oil_policy=v1/" + tileset + "\n");
            for (const auto& tileset : plugin.terrain_neighbor_tilesets)
                plugin.configuration.append("engine:terrain_neighbor_blend=" + tileset + "\n");
            for (const auto& command : replay_commands) {
                if (replay_command_owners[command.kind] != &plugin) continue;
                plugin.configuration.append(command.simulation.execute ? "simulation-command:" : "replay-command:");
                plugin.configuration.append(std::to_string(command.kind) + "/" + std::to_string(command.version));
                if (command.simulation.execute)
                    plugin.configuration.append(installed && installed->status(simulation_commands_feature) == RF_FEATURE_ACTIVE
                        ? "/live" : "/archive");
                if (command.sender_claimed) plugin.configuration.append("/send");
                plugin.configuration.push_back('\n');
            }
            plugin.networked = plugin.descriptor->network_mode == RF_NETWORK_REQUIRED ||
                !plugin.configuration.empty();
            // Classification comes first: this marker must not promote local-only consumers.
            if (plugin.networked) plugin.configuration.append(simulation_sdk_contract);
        }
        // Compare with a canonical ID order, independent of discovery and profile settings.
        std::string_view previous;
        bool reordered = false;
        for (const auto& plugin : plugins) {
            if (!plugin->networked) continue;
            reordered |= plugin->id < previous;
            previous = plugin->id;
        }
        if (!reordered) return;
        std::size_t rank = 0;
        for (const auto& plugin : plugins)
            if (plugin->networked)
                plugin->configuration.append("load-order:" + std::to_string(++rank) + "\n");
    }

    static bool __stdcall active_required_id(void* context, const char* id) noexcept {
        if (!context || !id) return false;
        for (const auto& entry : static_cast<Loaded*>(context)->owner.plugins)
            if (entry->id == id) return entry->active_required_id;
        return false;
    }

    static RoNFixesNetworkedPluginV1 gameplay_plugin(const Loaded& plugin) noexcept {
        return {plugin.descriptor->id, plugin.descriptor->version, plugin.path.c_str(), plugin.configuration.c_str()};
    }

    static std::uint32_t __stdcall networked_plugin(void* context, std::uint32_t index,
                                                    RoNFixesNetworkedPluginV1* entry) noexcept {
        if (!entry) return 0;
        for (const auto& plugin : static_cast<Loaded*>(context)->owner.plugins) {
            if (!plugin->networked) continue;
            if (index-- != 0) continue;
            *entry = gameplay_plugin(*plugin);
            return 1;
        }
        return 0;
    }

    RoNFixesPluginHostV1 host(Loaded& plugin) noexcept {
        return {sizeof(RoNFixesPluginHostV1), game.c_str(), profile.c_str(), log_path.c_str(),
                restart_mapping, artifact_mapping, &plugin, submit, install_late, remove_late,
                feature_enabled, networked_plugin};
    }
};

NativePlugins::NativePlugins(const std::filesystem::path& game, const std::filesystem::path& profile,
                             const std::filesystem::path& builtins, const std::filesystem::path& log,
                             std::uintptr_t restart_mapping, std::uintptr_t artifact_mapping)
    : state_(std::make_unique<State>()) {
    state_->game = game.wstring();
    state_->profile = std::filesystem::absolute(profile).wstring();
    state_->builtins = builtins.wstring();
    state_->log_path = log.wstring();
    state_->restart_mapping = restart_mapping;
    state_->artifact_mapping = artifact_mapping;
}
NativePlugins::~NativePlugins() = default;

void NativePlugins::queue(void* image, HookRequest hook) {
    if (hook.owner.empty()) hook.owner = "ronmodbase";
    state_->image_for(image).plans.push_back(std::move(hook));
}

bool NativePlugins::preparing_plugin() const noexcept {
    return std::ranges::any_of(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
}

std::uint32_t NativePlugins::register_replay_command(void* image, replay_playback::CurrentSession session,
                                                      const RONModBaseReplayCommandV1* command,
                                                      RONModBaseReplayCommandConflictV1* conflict) {
    if (!command || command->size != sizeof(*command) || !command->kind || command->kind > UINT8_MAX ||
        !command->version || command->version > UINT8_MAX || !command->validate || !command->execute)
        return RONMODBASE_REPLAY_COMMAND_INVALID_ARGUMENT;
    return register_command(image, session, {static_cast<std::uint8_t>(command->kind),
        static_cast<std::uint8_t>(command->version), nullptr, nullptr, *command}, conflict);
}

std::uint32_t NativePlugins::register_simulation_command(void* image, replay_playback::CurrentSession session,
    const RONModBaseSimulationCommandV1* command, RONModBaseReplayCommandConflictV1* conflict) {
    if (!command || command->size != sizeof(*command) || !command->kind || command->kind > UINT8_MAX ||
        !command->version || command->version > UINT8_MAX || !command->validate || !command->execute)
        return RONMODBASE_REPLAY_COMMAND_INVALID_ARGUMENT;
    return register_command(image, session, {static_cast<std::uint8_t>(command->kind),
        static_cast<std::uint8_t>(command->version), nullptr, nullptr, {}, false, *command}, conflict);
}

std::uint32_t NativePlugins::register_command(void* image, replay_playback::CurrentSession session,
    const host_commands::Registration& command, RONModBaseReplayCommandConflictV1* conflict,
    std::vector<HookRequest> additional_plans, RONModBaseHookConflictV1* hook_conflict) {
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_REPLAY_COMMAND_UNAVAILABLE;
    auto& owner = state_->replay_command_owners[command.kind];
    auto& commands = state_->replay_commands;
    if (owner && (owner != current->get() || std::ranges::any_of(commands, [&](const auto& entry) {
            return entry.kind == command.kind && entry.version == command.version;
        }))) {
        if (conflict) owner->id.copy(conflict->owner, sizeof(conflict->owner) - 1);
        return RONMODBASE_REPLAY_COMMAND_CONFLICT;
    }
    const bool first = commands.empty();
    const bool first_live = command.simulation.execute && std::ranges::none_of(commands, [](const auto& entry) {
        return entry.simulation.execute != nullptr;
    });
    commands.reserve(commands.size() + 1);
    if (first || first_live || !additional_plans.empty()) {
        const auto base = reinterpret_cast<std::uintptr_t>(image);
        auto plans = state_->replay_plans(base, session, first_live);
        if (first && !state_->command_decoder_queued) {
            auto decoder = host_commands::plans(base, {});
            std::ranges::move(decoder, std::back_inserter(plans));
        }
        std::ranges::move(additional_plans, std::back_inserter(plans));
        RONModBaseHookConflictV1 blocked{};
        const auto result = try_queue_shared_group(image, plans, &blocked);
        if (result != RONMODBASE_HOOK_GROUP_OK) {
            if (result != RONMODBASE_HOOK_GROUP_CONFLICT) return RONMODBASE_REPLAY_COMMAND_UNAVAILABLE;
            if (conflict) std::string_view(blocked.owner.owner).copy(conflict->owner, sizeof(conflict->owner) - 1);
            if (hook_conflict) *hook_conflict = blocked;
            return RONMODBASE_REPLAY_COMMAND_CONFLICT;
        }
        state_->mark_replay_queued(first_live, image);
        state_->command_decoder_queued = true;
        host_commands::require_extended_decoder(true);
    }
    commands.push_back(command);
    owner = current->get();
    return RONMODBASE_REPLAY_COMMAND_OK;
}

std::uint32_t NativePlugins::claim_simulation_command_sender(void* image, std::uint32_t kind, std::uint32_t version,
    RONModBaseSimulationCommandSenderV1* sender, RONModBaseReplayCommandConflictV1* conflict) {
    if (!sender || !kind || kind > UINT8_MAX || !version || version > UINT8_MAX)
        return RONMODBASE_REPLAY_COMMAND_INVALID_ARGUMENT;
    const auto& address_space_command = host_commands::host_virtual_address_space_command();
    if (state_->host_virtual_address_space_queued && kind == address_space_command.kind &&
        version == address_space_command.version) return RONMODBASE_REPLAY_COMMAND_UNAVAILABLE;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_REPLAY_COMMAND_UNAVAILABLE;
    const auto owner = state_->replay_command_owners[kind];
    if (owner && owner != current->get()) {
        if (conflict) owner->id.copy(conflict->owner, sizeof(conflict->owner) - 1);
        return RONMODBASE_REPLAY_COMMAND_CONFLICT;
    }
    const auto found = std::ranges::find_if(state_->replay_commands, [&](const auto& entry) {
        return entry.kind == kind && entry.version == version && entry.simulation.execute;
    });
    if (found == state_->replay_commands.end()) return RONMODBASE_REPLAY_COMMAND_UNAVAILABLE;

    if (!state_->command_turn_queued || !state_->object_lifetimes_queued) {
        const auto base = reinterpret_cast<std::uintptr_t>(image);
        auto plans = state_->lifetime_plans(base);
        if (!state_->command_turn_queued)
            std::ranges::move(selection_orders_service::outbox_plans(
                base, !state_->group_append_queued, !state_->command_append_queued),
                std::back_inserter(plans));
        RONModBaseHookConflictV1 blocked{};
        const auto accepted = try_queue_shared_group(image, plans, &blocked);
        if (accepted == RONMODBASE_HOOK_GROUP_CONFLICT) {
            if (conflict) std::string_view(blocked.owner.owner).copy(conflict->owner, sizeof(conflict->owner) - 1);
            return RONMODBASE_REPLAY_COMMAND_CONFLICT;
        }
        if (accepted != RONMODBASE_HOOK_GROUP_OK) return RONMODBASE_REPLAY_COMMAND_UNAVAILABLE;
        state_->enable_lifetimes();
        state_->mark_group_append_queued(image);
        state_->mark_command_append_queued(image);
        state_->command_turn_queued = true;
    }
    (*current)->object_lifetimes = true;
    found->sender_claimed = true;
    *sender = {(kind << 8) | version, host_commands::queue_from_plugin};
    return RONMODBASE_REPLAY_COMMAND_OK;
}

void NativePlugins::refresh_network_inventory(const FeatureSnapshot& snapshot) {
    state_->update_network_inventory(&snapshot);
}

bool NativePlugins::has_host_virtual_address_space() const noexcept {
    return state_->host_virtual_address_space_queued;
}

std::uint32_t NativePlugins::request_host_virtual_address_space(void* image, replay_playback::CurrentSession session,
    RONModBaseHookConflictV1* conflict) {
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (state_->host_virtual_address_space_queued) {
        (*current)->host_virtual_address_space = true;
        return RONMODBASE_HOOK_GROUP_OK;
    }

    const auto& command = host_commands::host_virtual_address_space_command();
    if (const auto* owner = state_->replay_command_owners[command.kind]) {
        if (conflict) owner->id.copy(conflict->owner.owner, sizeof(conflict->owner.owner) - 1);
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }

    const auto base = reinterpret_cast<std::uintptr_t>(image);
    auto plans = state_->lifetime_plans(base);
    if (!state_->simulation_frame_queued) plans.push_back(SimulationDispatch::plan());
    if (!state_->command_turn_queued)
        std::ranges::move(selection_orders_service::outbox_plans(
            base, !state_->group_append_queued, !state_->command_append_queued),
            std::back_inserter(plans));
    const host_commands::Registration registration{static_cast<std::uint8_t>(command.kind),
        static_cast<std::uint8_t>(command.version), nullptr, nullptr, {}, false, command, false};
    state_->simulation_state.subscribe("ronmodbase.host_virtual_address_space", host_commands::host_virtual_address_space_checkpoint(),
        SimulationStateDispatch::CheckpointRequirement::required_for_recovery);
    std::uint32_t result;
    try { result = register_command(image, session, registration, nullptr, std::move(plans), conflict); }
    catch (...) {
        state_->simulation_state.remove_last();
        throw;
    }
    if (result != RONMODBASE_REPLAY_COMMAND_OK) {
        state_->simulation_state.remove_last();
        return result == RONMODBASE_REPLAY_COMMAND_CONFLICT ? RONMODBASE_HOOK_GROUP_CONFLICT :
            RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    }
    state_->enable_lifetimes();
    state_->mark_group_append_queued(image);
    state_->mark_command_append_queued(image);
    state_->command_turn_queued = true;
    state_->simulation_frame_queued = true;
    state_->host_virtual_address_space_queued = true;
    (*current)->host_virtual_address_space = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::span<const host_commands::Registration> NativePlugins::replay_commands() const noexcept {
    return state_->replay_commands;
}

bool NativePlugins::has_map_size_profiles() const noexcept {
    return !state_->map_size_claims.empty();
}

bool NativePlugins::has_object_capacity_profile() const noexcept {
    return state_->object_capacity_claims.effective().has_value();
}

bool NativePlugins::has_replay_observation() const noexcept {
    for (const auto& plugin : state_->plugins) {
        if (!plugin->packaged || plugin->id != "mod_content" || !plugin->descriptor->feature_status) continue;
        const auto status = plugin->descriptor->feature_status;
        return status(mods::replay_observation_feature) == RF_FEATURE_ACTIVE || status("mod_observation") == RF_FEATURE_ACTIVE;
    }
    return false;
}

bool NativePlugins::prepare_automatic_scripts(void* image, replay_playback::CurrentSession current,
    const automatic_scripts::Order& order, bool record, Log& log) {
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    try {
        auto bhs = std::make_unique<automatic_script_runtime::Runtime>(base, order, state_->game,
            state_->simulation_work_queued ? SimulationDispatch::invoke_frame_script : nullptr);
        auto plans = state_->replay_plans(base, current, record);
        const auto append = [&](auto more) { std::ranges::move(more, std::back_inserter(plans)); };
        append(automatic_script_hooks::plans(base));
        append(automatic_script_hooks::lifecycle_plans(base));
        plans.push_back(automatic_script_compiler::localization_plan(base));
        append(automatic_script_compiler::resolve_plans(base));
        if (!state_->simulation_state_queued) append(state_->simulation_state.plans(base));
        RONModBaseHookConflictV1 conflict{};
        if (try_queue_shared_group(image, plans, &conflict) != RONMODBASE_HOOK_GROUP_OK) {
            log.write(std::string("BHS hooks unavailable: ") + conflict.owner.owner);
            return false;
        }
        state_->mark_replay_queued(record, image);
        state_->simulation_state.enable_bhs_checkpoint(bhs->session());
        state_->simulation_state_queued = true;
        state_->automatic_bhs = std::move(bhs);
        return true;
    } catch (const std::exception& error) {
        log.write(std::string("BHS hooks unavailable: ") + error.what());
        return false;
    }
}

std::uint32_t NativePlugins::request_object_capacity(void* image, replay_playback::CurrentSession session,
    const RONModBaseObjectCapacityProfileV1* profile, RONModBaseObjectCapacityClaimV1* claim) {
    if (claim) *claim = {};
    if (!profile || !object_capacity::valid_profile(*profile)) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    const auto observation = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->id == "mod_content"; });
    bool providers_ready = image && session && state_->config && state_->config->enabled("mod_observation") &&
        find_export("mod_content", mods::bind_replay_artifact_export) &&
        find_export("mod_content", mods::bind_gameplay_input_export);
    // A consumer can precede mod_content. Its final readiness is
    // checked before start; an already-prepared provider must be active now.
    if (observation != state_->plugins.end() && (*observation)->prepared && state_->preparing_features) {
        const auto status = state_->preparing_features->status("mod_observation");
        providers_ready &= status == RF_FEATURE_ACTIVE || status == RF_FEATURE_ACTIVE_VIA_BUNDLE;
    }
    const auto result = state_->object_capacity_claims.request((*current)->id, *profile, claim, providers_ready,
        [&](RONModBaseHookConflictV1* conflict) {
            const auto base = reinterpret_cast<std::uintptr_t>(image);
            std::vector<HookRequest> plans;
            const auto append = [&](auto group) {
                std::ranges::move(group, std::back_inserter(plans));
            };
            append(state_->lifetime_plans(base));
            append(object_capacity::FreshInitialization::plans(base, !state_->native_load_result_queued));
            if (!state_->simulation_recovery_queued) append(SimulationStateDispatch::recovery_plans(base));
            if (!state_->stock_scenario_export) plans.push_back(object_capacity::scenario_export_plan(base));
            append(state_->replay_plans(base, session, true));
            const auto accepted = try_queue_shared_group(image, plans, conflict);
            if (accepted != RONMODBASE_HOOK_GROUP_OK) return accepted;
            state_->enable_lifetimes();
            state_->simulation_recovery_queued = true;
            state_->native_load_result_queued = true;
            state_->stock_scenario_export = true;
            state_->mark_replay_queued(true, image);
            state_->object_capacity_image = image;
            return std::uint32_t{RONMODBASE_HOOK_GROUP_OK};
        });
    if (result == RONMODBASE_HOOK_GROUP_OK) (*current)->object_capacity = true;
    return result;
}

std::uint32_t NativePlugins::claim_map_size_profiles(void* image, replay_playback::CurrentSession session,
    std::span<const map_size_profiles::Profile> profiles, RONModBaseMapSizeProfilesConflictV1* conflict,
    std::span<const RONModBaseXmlPathClaimV1> paths, RONModBaseXmlPathConflictV1* path_conflict,
    bool share_identical_content) {
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end() || !state_->config || !state_->config->enabled("mod_observation") ||
        !find_export("mod_content", mods::bind_replay_artifact_export) ||
        !find_export("mod_content", mods::bind_gameplay_input_export) ||
        !find_export("mod_content", mods::bind_scenario_guard_export)) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    for (const auto& profile : profiles) {
        const auto side = map_size_profiles::maximum_side(profile);
        if (!side) return RONMODBASE_HOOK_GROUP_REFUSED;
        if (state_->world_coordinate_floor < map_size_profiles::required_coordinate_capacity(side) ||
            (side > 140 && !state_->terrain_picking))
            return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    }
    const auto& owner = (*current)->id;
    const auto register_profiles = [&] {
        return state_->map_size_claims.claim(owner, profiles, conflict, [&](bool first) {
            const bool guard_random = !state_->map_size_random_guarded && std::ranges::any_of(profiles, [](const auto& profile) {
                return RONModBaseMapSizeRandomCandidatesV1(profile.style) != 0;
            });
            auto plans = paths.empty() ? std::vector<HookRequest>{} : state_->xml_path_plans(true, false);
            if (first) {
                const auto base = reinterpret_cast<std::uintptr_t>(image);
                auto lifetime = state_->lifetime_plans(base);
                auto shape = map_size_profiles::Dispatch::plans(base);
                auto allocations = map_size_profiles::WorldAllocationScope::plans();
                auto saved_world = SimulationStateDispatch::world_load_plans(base, !state_->native_load_result_queued);
                auto scenario = scenario_import::plans(base);
                auto replay = state_->replay_plans(base, session, true);
                std::ranges::move(lifetime, std::back_inserter(plans));
                std::ranges::move(shape, std::back_inserter(plans));
                std::ranges::move(allocations, std::back_inserter(plans));
                std::ranges::move(saved_world, std::back_inserter(plans));
                std::ranges::move(scenario, std::back_inserter(plans));
                std::ranges::move(replay, std::back_inserter(plans));
            }
            if (guard_random) {
                auto guards = map_size_profiles::Dispatch::random_selector_plans(reinterpret_cast<std::uintptr_t>(image));
                std::ranges::move(guards, std::back_inserter(plans));
            }
            if (!plans.empty()) {
                const auto status = try_queue_shared_group(image, plans, conflict ? &conflict->hook_conflict : nullptr);
                if (status != RONMODBASE_HOOK_GROUP_OK) return status;
            }
            if (first) {
                state_->enable_lifetimes();
                state_->mark_replay_queued(true, image);
                state_->map_size_image = image;
                state_->native_load_result_queued = true;
            }
            if (guard_random) state_->map_size_random_guarded = true;
            if (!paths.empty()) state_->mark_xml_path_queued(true, false);
            return std::uint32_t{RONMODBASE_HOOK_GROUP_OK};
        });
    };
    const auto first = state_->map_size_claims.empty();
    const auto reuse = share_identical_content ? XmlPathDispatch::ExistingRoute::same_content
                                               : XmlPathDispatch::ExistingRoute::same_pinned_source;
    const auto result = paths.empty() ? register_profiles()
        : state_->xml_paths.claim(owner, paths, path_conflict, register_profiles, false, reuse);
    if (first && result == RONMODBASE_HOOK_GROUP_OK) {
        try {
            auto presentation = map_size_profiles::Dispatch::menu_plans();
            state_->map_size_labels = try_queue_shared_group(image, presentation) == RONMODBASE_HOOK_GROUP_OK;
            // Keep the setup labels and the size claim even if a separate loading UI owns this call.
            if (state_->map_size_labels) {
                auto loading = map_size_profiles::Dispatch::loading_label_plans();
                try_queue_shared_group(image, loading);
            }
        } catch (const std::exception& error) {
            runtime_event(error.what());
        }
    }
    return result;
}

std::uint32_t NativePlugins::set_map_size_profile_label(unsigned style, unsigned slot, std::wstring_view label,
                                                        RONModBaseMapSizeProfilesConflictV1* conflict) {
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end() || !state_->map_size_labels) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    return state_->map_size_claims.set_label((*current)->id, style, slot, label, conflict);
}

std::uint32_t NativePlugins::register_tooltip_value(const RONModBaseTooltipValueRegistrationV1* registration,
                                                    RONModBaseTooltipValueResultV1* result) {
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_TOOLTIP_VALUE_UNAVAILABLE;
    RONModBaseTooltipValueResultV1 prior{};
    const auto& id = (*current)->id;
    const auto status = state_->tooltip_values.register_value(id, registration, &prior);
    if (result) *result = prior;
    if (status == RONMODBASE_TOOLTIP_VALUE_REPLACED) {
        try {
            const std::wstring_view key(registration->help_key, registration->help_key_length);
            const auto kind = registration->kind == RONMODBASE_TOOLTIP_VALUE_NUMBER ? "NUMBER" : "STRING";
            runtime_event(std::format("Tooltip {} ${}{}: {} replaced {}", utf8(key), kind, registration->index,
                id, prior.owner));
        } catch (...) {
            // Logging cannot change the result of an already accepted replacement.
        }
    }
    return status;
}

const TooltipValues& NativePlugins::tooltip_values() const noexcept {
    return state_->tooltip_values;
}

std::uint32_t NativePlugins::request_stock_scenario_export(void* image, RONModBaseHookConflictV1* conflict) {
    if (conflict) *conflict = {};
    if (!preparing_plugin()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (state_->stock_scenario_export) return RONMODBASE_HOOK_GROUP_OK;
    auto plan = object_capacity::scenario_export_plan(reinterpret_cast<std::uintptr_t>(image));
    const auto result = try_queue_shared_group(image, std::span(&plan, 1), conflict);
    state_->stock_scenario_export = result == RONMODBASE_HOOK_GROUP_OK;
    return result;
}

std::uint32_t NativePlugins::request_unit_slot_notifications(void* image, RONModBaseHookConflictV1* conflict) {
    if (conflict) *conflict = {};
    if (!preparing_plugin()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (state_->unit_slot_notifications_image) return RONMODBASE_HOOK_GROUP_OK;
    auto plans = unit_slot_room::notification_plans();
    const auto result = try_queue_shared_group(image, plans, conflict);
    if (result == RONMODBASE_HOOK_GROUP_OK) state_->unit_slot_notifications_image = image;
    return result;
}

std::uint32_t NativePlugins::request_unit_slot_room(void* image, RONModBaseHookConflictV1* conflict) {
    if (conflict) *conflict = {};
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (!state_->unit_slot_room) {
        auto plans = unit_slot_room::plans(reinterpret_cast<std::uintptr_t>(image));
        const auto result = try_queue_shared_group(image, plans, conflict);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        state_->unit_slot_room = true;
        try {
            auto carrier = unit_slot_room::carrier_queue_plans();
            state_->unit_slot_carrier_queue =
                try_queue_shared_group(image, carrier) == RONMODBASE_HOOK_GROUP_OK;
            if (!state_->unit_slot_carrier_queue) runtime_event("Carrier training: slot retry hook already owned");
        } catch (const std::exception& error) {
            runtime_event(error.what());
        }
        try {
            auto building = unit_slot_room::building_queue_plans();
            state_->unit_slot_building_queue =
                try_queue_shared_group(image, building) == RONMODBASE_HOOK_GROUP_OK;
            if (!state_->unit_slot_building_queue) runtime_event("Building training: slot retry hook unavailable");
        } catch (const std::exception& error) {
            runtime_event(error.what());
        }
    }
    (*current)->unit_slot_room = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_world_coordinate_capacity(void* image, std::uint32_t minimum_entries_per_side,
                                                              RONModBaseHookConflictV1* conflict) {
    if (!minimum_entries_per_side || minimum_entries_per_side > RONMODBASE_WORLD_COORDINATE_CAPACITY_MAX)
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    auto& floor = state_->world_coordinate_floor;
    if (!floor) {
        auto plans = world_coordinates::plans(reinterpret_cast<std::uintptr_t>(image));
        const auto result = try_queue_shared_group(image, plans, conflict);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
    }
    floor = std::max(floor, minimum_entries_per_side);
    (*current)->world_coordinate_capacity = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_embark_search_radius(void* image, std::uint32_t cells,
    RONModBaseEmbarkSearchRadiusClaimV1* claim) {
    if (!cells || cells > embark_search::max_radius_cells) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (claim) *claim = {};

    auto& effective = state_->embark_radius;
    if (!effective) {
        if (!state_->embark_image) {
            auto plans = embark_search::plans();
            const auto result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr);
            if (result != RONMODBASE_HOOK_GROUP_OK) return result;
            state_->embark_image = image;
        }
        effective = cells;
        state_->embark_radius_owner = (*current)->id;
    }
    if (claim) {
        claim->minimum_path_cells = effective;
        state_->embark_radius_owner.copy(claim->owner, sizeof(claim->owner) - 1);
    }
    if (effective != cells) {
        try { runtime_event(std::format("{} requested embark search radius {}; {} owns radius {}",
                                        (*current)->id, cells, state_->embark_radius_owner, effective)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    (*current)->embark_radius = effective;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_object_lifetimes(void* image, RONModBaseHookConflictV1* conflict) {
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (!state_->object_lifetimes_queued) {
        auto plans = state_->lifetime_plans(reinterpret_cast<std::uintptr_t>(image));
        const auto result = try_queue_shared_group(image, plans, conflict);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        state_->enable_lifetimes();
    }
    (*current)->object_lifetimes = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_embark_retry(void* image, std::uint32_t frames,
    RONModBaseEmbarkRetryClaimV1* claim) {
    if (!frames || frames > embark_search::max_retry_frames) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (claim) *claim = {};

    auto& effective = state_->embark_retry;
    if (!effective) {
        const auto base = reinterpret_cast<std::uintptr_t>(image);
        std::vector<HookRequest> plans;
        const auto append = [&](auto group) {
            for (auto& plan : group) plans.push_back(std::move(plan));
        };
        if (!state_->embark_image) append(embark_search::plans());
        append(state_->lifetime_plans(base));

        state_->simulation_state.subscribe(embark_search::retry_state_id, embark_search::retry_state);
        std::uint32_t result{};
        try { result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr); }
        catch (...) {
            state_->simulation_state.remove_last();
            throw;
        }
        if (result != RONMODBASE_HOOK_GROUP_OK) {
            state_->simulation_state.remove_last();
            return result;
        }
        state_->enable_lifetimes();
        state_->embark_image = image;
        effective = frames;
        state_->embark_retry_owner = (*current)->id;
    }
    if (claim) {
        claim->retry_frames = effective;
        state_->embark_retry_owner.copy(claim->owner, sizeof(claim->owner) - 1);
    }
    if (effective != frames) {
        try { runtime_event(std::format("{} requested embark retry {}; {} owns {} frames",
                                        (*current)->id, frames, state_->embark_retry_owner, effective)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    (*current)->embark_retry = effective;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_unit_exit_placement(void* image, std::uint32_t radius,
    RONModBaseUnitExitPlacementClaimV1* claim) {
    if (radius > unit_exit_placement::max_radius) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (claim) *claim = {};

    auto& effective = state_->unit_exit_placement;
    auto& owner = state_->unit_exit_placement_owner;
    if (!effective.image) {
        const auto base = reinterpret_cast<std::uintptr_t>(image);
        auto plans = unit_exit_placement::plans(base, radius != 0);
        const auto result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        effective = {base, static_cast<int>(radius)};
        owner = (*current)->id;
    }
    if (claim) {
        claim->radius_path_cells = static_cast<std::uint32_t>(effective.radius);
        owner.copy(claim->owner, sizeof(claim->owner) - 1);
    }
    if (effective.radius != static_cast<int>(radius)) {
        try { runtime_event(std::format("{} requested unit exit radius {}; {} owns radius {}",
                                        (*current)->id, radius, owner, effective.radius)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    (*current)->unit_exit_placement = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_air_garrison_roster(void* image, std::uint32_t aircraft,
    RONModBaseAirGarrisonRosterClaimV1* claim) {
    if (aircraft > UINT16_MAX) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (claim) *claim = {};

    auto& effective = state_->air_garrison_aircraft;
    auto& owner = state_->air_garrison_owner;
    const auto report = [&] {
        if (!claim) return;
        claim->fallback_aircraft = effective;
        owner.copy(claim->owner, sizeof(claim->owner) - 1);
    };
    if (aircraft && effective && aircraft != effective) {
        report();
        try { runtime_event(std::format("{} requested air garrison type {}; {} owns type {}",
                                        (*current)->id, aircraft, owner, effective)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }

    const auto base = reinterpret_cast<std::uintptr_t>(image);
    std::vector<HookRequest> plans;
    const auto append = [&](auto sites) {
        plans.insert(plans.end(), std::make_move_iterator(sites.begin()), std::make_move_iterator(sites.end()));
    };
    if (!state_->air_garrison_image) append(air_garrison_roster::filter_plans());
    if (aircraft && !effective) append(air_garrison_roster::fallback_plans(base));
    if (!plans.empty()) {
        const auto result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        state_->air_garrison_image = base;
        if (aircraft) {
            effective = aircraft;
            owner = (*current)->id;
        }
    }
    report();
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_garrison_rule(void* image, std::uint32_t building, std::uint32_t domain,
    std::uint32_t behavior, RONModBaseGarrisonClaimV1* claim) {
    if (building > UINT16_MAX || domain > RONMODBASE_GARRISON_AIR ||
        (behavior != RONMODBASE_GARRISON_NATIVE && behavior != RONMODBASE_GARRISON_ALLOW))
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (claim) *claim = {};

    auto& plugin = **current;
    auto& rules = state_->garrison_rules;
    const auto key = garrison_rules::key(building, domain);
    const auto existing = std::ranges::find_if(rules, [&](const auto& rule) {
        return rule.building == building && rule.domain == domain;
    });
    const auto report = [&](const garrison_rules::Rule& rule) {
        if (!claim) return;
        claim->building_type = rule.building;
        claim->domain = rule.domain;
        claim->behavior = rule.behavior;
        rule.owner.copy(claim->owner, sizeof(claim->owner) - 1);
    };
    if (existing != rules.end()) {
        report(*existing);
        if (existing->behavior != behavior) {
            try { runtime_event(std::format("{} requested garrison rule {} for {}/{}; {} owns behavior {}",
                plugin.id, behavior, building, domain, existing->owner, existing->behavior)); }
            catch (...) {}
            return RONMODBASE_HOOK_GROUP_CONFLICT;
        }
    } else {
        const garrison_rules::Rule requested{building, domain, behavior, plugin.id};
        const auto base = reinterpret_cast<std::uintptr_t>(image);
        const auto needs_ejection = !state_->garrison_ejection_queued && garrison_rules::needs_airbase_ejection(requested);
        plugin.garrison_keys.reserve(plugin.garrison_keys.size() + 1);
        rules.reserve(rules.size() + 1);
        std::vector<HookRequest> plans;
        if (rules.empty()) plans.push_back(garrison_rules::eligibility_plan());
        if (needs_ejection) plans.push_back(garrison_rules::ejection_plan(base));
        if (!plans.empty()) {
            const auto result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr);
            if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        }
        state_->garrison_image = base;
        state_->garrison_ejection_queued |= needs_ejection;
        rules.push_back(requested);
        std::ranges::sort(rules, {}, [](const auto& rule) { return garrison_rules::key(rule.building, rule.domain); });
        report(requested);
    }
    if (!std::ranges::contains(plugin.garrison_keys, key)) plugin.garrison_keys.push_back(key);
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_boat_collision_rule(void* image, std::uint32_t type,
    std::uint32_t behavior, RONModBaseBoatCollisionClaimV1* claim) {
    if (type > UINT16_MAX || (behavior != RONMODBASE_BOAT_COLLISION_NATIVE && behavior != RONMODBASE_BOAT_COLLISION_SKIP))
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (claim) *claim = {};

    auto& plugin = **current;
    auto& rules = state_->boat_collision_rules;
    const auto effective = std::ranges::find(rules, type, &boat_collision::Rule::type);
    if (effective != rules.end()) {
        const auto owner = effective->owner;
        if (claim) {
            claim->type = type;
            claim->behavior = effective->behavior;
            owner.copy(claim->owner, sizeof(claim->owner) - 1);
        }
        if (effective->behavior != behavior) {
            try { runtime_event(std::format("{} requested boat collision rule {} for {}; {} owns behavior {}",
                plugin.id, behavior, type, owner, effective->behavior)); }
            catch (...) {}
            return RONMODBASE_HOOK_GROUP_CONFLICT;
        }
    } else {
        plugin.boat_collision_types.reserve(plugin.boat_collision_types.size() + 1);
        rules.reserve(rules.size() + 1);
        if (rules.empty()) {
            auto plans = boat_collision::plans(reinterpret_cast<std::uintptr_t>(image));
            const auto result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr);
            if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        }
        rules.push_back({type, behavior, plugin.id});
        if (claim) {
            claim->type = type;
            claim->behavior = behavior;
            plugin.id.copy(claim->owner, sizeof(claim->owner) - 1);
        }
    }
    if (!std::ranges::contains(plugin.boat_collision_types, type)) plugin.boat_collision_types.push_back(type);
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_unit_soft_collision(void* image, std::uint32_t relationship,
    RONModBaseUnitSoftCollisionClaimV1* claim) {
    if (relationship != RONMODBASE_UNIT_SOFT_COLLISION_SAME_GROUP &&
        relationship != RONMODBASE_UNIT_SOFT_COLLISION_SAME_OWNER)
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (claim) *claim = {};

    auto& effective = state_->unit_soft_collision;
    if (!effective) {
        auto plans = unit_soft_collision::plans(relationship);
        const auto result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        effective = relationship;
        state_->unit_soft_collision_owner = (*current)->id;
    }
    if (claim) {
        claim->relationship = effective;
        state_->unit_soft_collision_owner.copy(claim->owner, sizeof(claim->owner) - 1);
    }
    if (effective != relationship) {
        try { runtime_event(std::format("{} requested unit soft collision {}; {} owns relationship {}",
                                        (*current)->id, relationship, state_->unit_soft_collision_owner, effective)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    (*current)->unit_soft_collision = effective;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_commerce_rate_ceiling(void* image, std::uint32_t ceiling,
    RONModBaseCommerceRateCeilingClaimV1* claim) {
    if (!ceiling || ceiling > commerce_rate_ceiling::maximum) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (claim) *claim = {};

    auto& effective = state_->commerce_ceiling;
    if (!effective) {
        auto plans = commerce_rate_ceiling::plans(ceiling);
        const auto result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        effective = ceiling;
        state_->commerce_ceiling_owner = (*current)->id;
    }
    if (claim) {
        claim->ceiling = effective;
        state_->commerce_ceiling_owner.copy(claim->owner, sizeof(claim->owner) - 1);
    }
    if (effective != ceiling) {
        try { runtime_event(std::format("{} requested commerce rate ceiling {}; {} owns ceiling {}",
                                        (*current)->id, ceiling, state_->commerce_ceiling_owner, effective)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    (*current)->commerce_ceiling = effective;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_ai_spy_production_ratio(void* image, std::uint32_t combat_per_spy,
    RONModBaseAiSpyProductionRatioClaimV1* claim) {
    if (!combat_per_spy || combat_per_spy > ai_spy_production::max_ratio) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (claim) *claim = {};

    auto& ratio = state_->ai_spy_ratio;
    if (!ratio) {
        auto plans = ai_spy_production::plans(combat_per_spy);
        const auto result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        ratio = combat_per_spy;
        state_->ai_spy_ratio_owner = (*current)->id;
    }
    if (claim) {
        claim->combat_per_spy = ratio;
        state_->ai_spy_ratio_owner.copy(claim->owner, sizeof(claim->owner) - 1);
    }
    if (ratio != combat_per_spy) {
        try { runtime_event(std::format("{} requested AI spy ratio {}; {} owns ratio {}",
                                        (*current)->id, combat_per_spy, state_->ai_spy_ratio_owner, ratio)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    (*current)->ai_spy_ratio = ratio;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_caravan_capacity_multiplier(void* image, std::uint32_t multiplier,
    RONModBaseCaravanCapacityMultiplierClaimV1* claim) {
    if (claim) *claim = {};
    if (!multiplier || multiplier > caravan_capacity::maximum_multiplier) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    auto& effective = state_->caravan_capacity_multiplier;
    if (!effective) {
        auto plans = caravan_capacity::plans(multiplier);
        const auto result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        effective = multiplier;
        caravan_capacity::commerce_multiplier = multiplier;
        state_->caravan_capacity_owner = (*current)->id;
    }
    if (claim) {
        claim->multiplier = effective;
        state_->caravan_capacity_owner.copy(claim->owner, sizeof(claim->owner) - 1);
    }
    if (effective != multiplier) {
        try { runtime_event(std::format("{} requested caravan capacity multiplier {}; {} owns multiplier {}",
                                        (*current)->id, multiplier, state_->caravan_capacity_owner, effective)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    (*current)->caravan_capacity_multiplier = effective;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_city_capacity_table(void* image, const RONModBaseCityCapacityTableV1* request,
    RONModBaseCityCapacityClaimV1* claim) {
    city_capacity::Table table{};
    if (request) std::ranges::copy(request->base_by_civics, table.begin());
    if (claim) *claim = {};
    if (std::ranges::find(table, 0) != table.end()) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    auto& effective = state_->city_capacity_table;
    if (!effective.front()) {
        auto plans = city_capacity::plans();
        const auto result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        effective = table;
        city_capacity::base_limits = table;
        state_->city_capacity_owner = (*current)->id;
    }
    if (claim) {
        std::ranges::copy(effective, claim->effective.base_by_civics);
        state_->city_capacity_owner.copy(claim->owner, sizeof(claim->owner) - 1);
    }
    if (effective != table) {
        try { runtime_event(std::format("{} requested a different civic city capacity table owned by {}",
                                        (*current)->id, state_->city_capacity_owner)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    (*current)->city_capacity_enabled = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_ai_city_spacing(void* image, std::uint32_t factor,
    RONModBaseAiCitySpacingClaimV1* claim) {
    if (claim) *claim = {};
    if (!factor || factor > ai_city_spacing::maximum_per_mille) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    auto& effective = state_->ai_city_spacing_factor;
    if (!effective) {
        const auto base = reinterpret_cast<std::uintptr_t>(image);
        auto plans = ai_city_spacing::plans(base, factor);
        const auto result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        effective = factor;
        ai_city_spacing::image = base;
        ai_city_spacing::per_mille = factor;
        state_->ai_city_spacing_owner = (*current)->id;
    }
    if (claim) {
        claim->per_mille = effective;
        state_->ai_city_spacing_owner.copy(claim->owner, sizeof(claim->owner) - 1);
    }
    if (effective != factor) {
        try { runtime_event(std::format("{} requested AI city spacing {}; {} owns factor {}",
                                        (*current)->id, factor, state_->ai_city_spacing_owner, effective)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    (*current)->ai_city_spacing_factor = effective;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_ai_economy_divisor(void* image, std::uint32_t cap,
    RONModBaseAiEconomyDivisorClaimV1* claim) {
    if (claim) *claim = {};
    if (!cap || cap > ai_economy_divisor::stock_cap) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    auto& effective = state_->ai_economy_divisor_cap;
    if (!effective) {
        auto plans = ai_economy_divisor::plans(cap);
        const auto result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        effective = cap;
        ai_economy_divisor::cap = cap;
        state_->ai_economy_divisor_owner = (*current)->id;
    }
    if (claim) {
        claim->cap = effective;
        state_->ai_economy_divisor_owner.copy(claim->owner, sizeof(claim->owner) - 1);
    }
    if (effective != cap) {
        try { runtime_event(std::format("{} requested AI economy divisor cap {}; {} owns cap {}",
                                        (*current)->id, cap, state_->ai_economy_divisor_owner, effective)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    (*current)->ai_economy_divisor_cap = effective;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_ai_unit_planning(void* image, const RONModBaseAiUnitPlanningLimitsV1* request,
    RONModBaseAiUnitPlanningClaimV1* claim) {
    const auto limits = request ? *request : RONModBaseAiUnitPlanningLimitsV1{};
    if (claim) *claim = {};
    if (!request || limits.base > INT32_MAX || limits.per_city_slot > INT32_MAX)
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    auto& effective = state_->ai_unit_planning_limits;
    if (!effective) {
        const auto base = reinterpret_cast<std::uintptr_t>(image);
        auto plans = ai_unit_planning::plans(base);
        const auto result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        effective = limits;
        ai_unit_planning::limits = limits;
        ai_unit_planning::native_planner = reinterpret_cast<ai_unit_planning::Planner>(
            base + ai_unit_planning::planner_rva);
        state_->ai_unit_planning_owner = (*current)->id;
    }
    if (claim) {
        claim->effective = *effective;
        state_->ai_unit_planning_owner.copy(claim->owner, sizeof(claim->owner) - 1);
    }
    if (effective->base != limits.base || effective->per_city_slot != limits.per_city_slot) {
        try { runtime_event(std::format("{} requested different AI unit planning limits owned by {}",
                                        (*current)->id, state_->ai_unit_planning_owner)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    (*current)->ai_unit_planning_enabled = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_ai_training_limit(void* image, std::uint32_t rule, std::uint32_t value,
    RONModBaseAiTrainingLimitClaimV1* claim) {
    if (claim) *claim = {};
    if (rule >= state_->ai_training_values.size() || !value || value > UINT16_MAX)
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    const bool facility = rule == RONMODBASE_AI_TRAINER_COUNT_MULTIPLIER;
    auto& effective = state_->ai_training_values[rule];
    auto& owner = state_->ai_training_owners[rule];
    if (!effective) {
        auto plans = facility ? ai_training_limits::facility_plans(value) : ai_training_limits::batch_plans(value);
        const auto result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        effective = value;
        if (facility) ai_training_limits::facility_multiplier = value;
        owner = (*current)->id;
    }
    if (claim) {
        claim->effective = effective;
        owner.copy(claim->owner, sizeof(claim->owner) - 1);
    }
    if (effective != value) {
        try { runtime_event(std::format("{} requested {} {}; {} owns value {}", (*current)->id,
                                        facility ? "AI facility multiplier" : "AI training batch size",
                                        value, owner, effective)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    (*current)->ai_training_values[rule] = effective;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_ai_aircraft_order_filter(void* image, std::int32_t aircraft_line,
    RONModBaseHookConflictV1* conflict) {
    if (conflict) *conflict = {};
    if (aircraft_line < 0 || aircraft_line > UINT16_MAX) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    auto& local = (*current)->ai_aircraft_order_filters;
    if (std::ranges::binary_search(local, aircraft_line)) return RONMODBASE_HOOK_GROUP_OK;
    auto& filtered = aircraft_orders::filtered_aircraft_lines;
    const bool already_filtered = std::ranges::binary_search(filtered, aircraft_line);
    local.reserve(local.size() + 1);
    if (!already_filtered) filtered.reserve(filtered.size() + 1);
    if (!state_->ai_aircraft_order_filter_queued) {
        auto plans = aircraft_orders::plans();
        const auto result = try_queue_shared_group(image, plans, conflict);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        aircraft_orders::image = reinterpret_cast<std::uintptr_t>(image);
        state_->ai_aircraft_order_filter_queued = true;
    }
    if (!already_filtered) filtered.insert(std::ranges::lower_bound(filtered, aircraft_line), aircraft_line);
    local.insert(std::ranges::lower_bound(local, aircraft_line), aircraft_line);
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_ai_gather_point_filter(void* image, std::int32_t building_type,
    RONModBaseHookConflictV1* conflict) {
    if (conflict) *conflict = {};
    if (building_type < 0) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    auto& local = (*current)->ai_gather_point_filters;
    if (std::ranges::binary_search(local, building_type)) return RONMODBASE_HOOK_GROUP_OK;
    auto& blocked = ai_gather_points::blocked_types;
    const bool already_blocked = std::ranges::binary_search(blocked, building_type);
    local.reserve(local.size() + 1);
    if (!already_blocked) blocked.reserve(blocked.size() + 1);
    ai_gather_points::prepare_diagnostic_type(building_type);
    if (!state_->ai_gather_point_filter_queued) {
        auto plan = ai_gather_points::plan();
        const auto result = try_queue_shared_group(image, std::span(&plan, 1), conflict);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        ai_gather_points::image = reinterpret_cast<std::uintptr_t>(image);
        state_->ai_gather_point_filter_queued = true;
    }
    if (!already_blocked) blocked.insert(std::ranges::lower_bound(blocked, building_type), building_type);
    local.insert(std::ranges::lower_bound(local, building_type), building_type);
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_autonomous_targeting(void* image, std::uint32_t rule,
    RONModBaseHookConflictV1* conflict) {
    if (conflict) *conflict = {};
    if (rule != RONMODBASE_AUTONOMOUS_TARGETING_SUPPRESS_AI_FIXED_WING) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (!state_->autonomous_targeting_queued) {
        auto plan = autonomous_targeting::plan();
        const auto result = try_queue_shared_group(image, std::span(&plan, 1), conflict);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        autonomous_targeting::image = reinterpret_cast<std::uintptr_t>(image);
        state_->autonomous_targeting_queued = true;
    }
    (*current)->ai_fixed_wing_autonomous_targeting = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_army_targeting(void* image, const RONModBaseArmyTargetingSettingsV1* request,
    RONModBaseArmyTargetingClaimV1* claim) {
    const auto settings = request ? *request : RONModBaseArmyTargetingSettingsV1{};
    if (claim) *claim = {};
    if (!settings.radius_tiles || settings.radius_tiles > army_targeting::maximum_radius_tiles ||
        (settings.flags & ~static_cast<std::uint32_t>(RONMODBASE_ARMY_TARGETING_RESERVE_FLANKS)))
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    auto& effective = state_->army_targeting_settings;
    if (!effective) {
        if (state_->army_flanking_owner.empty()) {
            auto plans = army_targeting::plans();
            const auto result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr);
            if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        }
        effective = settings;
        army_targeting::image = reinterpret_cast<std::uintptr_t>(image);
        army_targeting::settings = settings;
        state_->army_targeting_owner = (*current)->id;
    }
    if (claim) {
        claim->effective = *effective;
        state_->army_targeting_owner.copy(claim->owner, sizeof(claim->owner) - 1);
    }
    if (effective->radius_tiles != settings.radius_tiles || effective->flags != settings.flags) {
        try { runtime_event(std::format("{} requested different army targeting settings owned by {}",
                                        (*current)->id, state_->army_targeting_owner)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    (*current)->army_targeting_enabled = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_army_flanking(void* image, const RONModBaseArmyFlankingSettingsV1* request,
    RONModBaseArmyFlankingClaimV1* claim) {
    if (claim) *claim = {};
    if (!request || !request->cooldown_frames || request->cooldown_frames > 864000 ||
        !request->defender_radius_tiles || request->defender_radius_tiles > army_targeting::maximum_radius_tiles ||
        request->first_building_type > INT32_MAX || request->fallback_weight > UINT16_MAX ||
        request->weight_count > 1024 || (request->weight_count && !request->weights))
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    army_targeting::FlankingSettings requested{request->cooldown_frames, request->defender_radius_tiles,
        request->first_building_type, request->fallback_weight, {}};
    if (request->weight_count) requested.weights.assign(request->weights, request->weights + request->weight_count);
    auto& owner = state_->army_flanking_owner;
    if (owner.empty()) {
        auto configuration = std::format("engine:army_flanking={}:{}:{}:{}", requested.cooldown_frames,
            requested.defender_radius_tiles, requested.first_building_type, requested.fallback_weight);
        for (const auto weight : requested.weights) configuration.append(":" + std::to_string(weight));
        configuration.push_back('\n');

        const auto base = reinterpret_cast<std::uintptr_t>(image);
        std::vector<HookRequest> plans;
        const auto append = [&](auto group) {
            for (auto& plan : group) plans.push_back(std::move(plan));
        };
        if (!state_->army_targeting_settings) append(army_targeting::plans());
        if (!state_->simulation_state_queued) append(state_->simulation_state.plans(base));
        state_->simulation_state.subscribe(army_targeting::flanking_state_id, army_targeting::flanking_state);
        std::uint32_t result{};
        try { result = plans.empty() ? RONMODBASE_HOOK_GROUP_OK :
                try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr); }
        catch (...) {
            state_->simulation_state.remove_last();
            throw;
        }
        if (result != RONMODBASE_HOOK_GROUP_OK) {
            state_->simulation_state.remove_last();
            return result;
        }
        state_->simulation_state_queued = true;
        army_targeting::image = base;
        army_targeting::flanking = std::move(requested);
        state_->army_flanking_configuration = std::move(configuration);
        owner = (*current)->id;
    } else if (army_targeting::flanking != requested) {
        if (claim) owner.copy(claim->owner, sizeof(claim->owner) - 1);
        try { runtime_event(std::format("{} requested different army flanking settings owned by {}",
                                        (*current)->id, owner)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    if (claim) owner.copy(claim->owner, sizeof(claim->owner) - 1);
    (*current)->army_flanking_enabled = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_army_admission(void* image, std::uint32_t rule,
    RONModBaseArmyAdmissionClaimV1* claim) {
    if (claim) *claim = {};
    if (rule >= state_->army_admission_owners.size()) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    auto& owner = state_->army_admission_owners[rule];
    if (owner.empty()) {
        auto plans = army_admission::plans(rule);
        const auto result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        owner = (*current)->id;
    }
    if (claim) owner.copy(claim->owner, sizeof(claim->owner) - 1);
    (*current)->army_admission_rules[rule] = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_territory_budget(void* image, std::uint32_t blocks, std::uint32_t* accepted) {
    if (!blocks || blocks >= INT32_MAX) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    auto& budget = state_->territory_budget;
    if (!budget) {
        auto plans = territory_budget::plans(blocks);
        const auto result = try_queue_shared_group(image, plans);
        if (result != RONMODBASE_HOOK_GROUP_OK) {
            if (result == RONMODBASE_HOOK_GROUP_CONFLICT && accepted) *accepted = 0;
            return result;
        }
        budget = blocks;
        try { runtime_event(std::format("Territory update budget: {} blocks ({})", budget, (*current)->id)); }
        catch (...) {}
    }

    if (accepted) *accepted = budget;
    if (budget != blocks) {
        try { runtime_event(std::format("{} requested {} territory blocks; {} already reserved",
                                        (*current)->id, blocks, budget)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    (*current)->territory_budget = budget;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_river_search_budget(void* image, std::uint32_t budget,
                                                      RONModBaseRiverSearchClaimV1* claim) {
    if (!budget) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    const auto report = [&](std::uint32_t accepted, std::string_view owner) {
        if (!claim) return;
        *claim = {};
        claim->accepted_budget = accepted;
        owner.copy(claim->owner, sizeof(claim->owner) - 1);
    };

    auto& accepted = state_->river_search_budget;
    if (!accepted) {
        auto plans = state_->river_search.plans();
        RONModBaseHookConflictV1 conflict{};
        const auto result = try_queue_shared_group(image, plans, &conflict);
        if (result != RONMODBASE_HOOK_GROUP_OK) {
            if (result == RONMODBASE_HOOK_GROUP_CONFLICT) report(0, conflict.owner.owner);
            return result;
        }
        accepted = budget;
        state_->river_search_owner = (*current)->id;
    }
    report(accepted, state_->river_search_owner);
    if (accepted != budget) {
        try { runtime_event(std::format("{} requested river search budget {}; {} owns budget {}",
                                        (*current)->id, budget, state_->river_search_owner, accepted)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }

    (*current)->river_search_budget = budget;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_path_tree_cache(void* image, RONModBaseHookConflictV1* conflict) {
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (!state_->path_tree_cache_queued) {
        auto plans = state_->path_tree_cache.plans();
        const auto result = try_queue_shared_group(image, plans, conflict);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        state_->path_tree_cache_queued = true;
    }
    (*current)->path_tree_cache = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_path_search_budget(void* image, std::uint32_t block, std::uint32_t tile,
                                                       RONModBasePathSearchBudgetClaimV1* claim) {
    const auto valid = [](std::uint32_t value) {
        return !value || (value >= RONMODBASE_PATH_SEARCH_STOCK_MULTIPLIER && value <= RONMODBASE_PATH_SEARCH_MAX_MULTIPLIER);
    };
    if ((!block && !tile) || !valid(block) || !valid(tile)) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    auto& block_claim = state_->block_search_budget;
    auto& tile_claim = state_->tile_search_budget;
    const auto report = [&] {
        if (!claim) return;
        state_->report_fixed_search_budgets(*claim);
    };
    if (state_->path_search_quota) {
        report();
        const auto plans = path_search_budget::plans(reinterpret_cast<std::uintptr_t>(image));
        auto request = plans.front();
        request.owner = (*current)->id;
        const HookRange range{"", request.rva, static_cast<std::uint32_t>(request.expected.size()),
                              request.name, "path_search_quota", std::string(state_->quota_search_budget.owner), request.kind, 0};
        return State::report_conflict(state_->image_for(image), range, request, 0,
            claim ? &claim->hook_conflict : nullptr, RONMODBASE_HOOK_PLANNED);
    }
    const bool block_conflict = block && block_claim.multiplier && block_claim.multiplier != block;
    const bool tile_conflict = tile && tile_claim.multiplier && tile_claim.multiplier != tile;
    if (block_conflict || tile_conflict) {
        report();
        const auto& prior = block_conflict ? block_claim : tile_claim;
        try { runtime_event(std::format("{} requested {} search budget {}; {} owns budget {}", (*current)->id,
                                        block_conflict ? "block" : "tile", block_conflict ? block : tile,
                                        prior.owner, prior.multiplier)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }

    if (!block_claim.multiplier && !tile_claim.multiplier) {
        auto plans = path_search_budget::plans(reinterpret_cast<std::uintptr_t>(image));
        RONModBaseHookConflictV1 conflict{};
        const auto result = try_queue_shared_group(image, plans, &conflict);
        if (result != RONMODBASE_HOOK_GROUP_OK) {
            if (claim && result == RONMODBASE_HOOK_GROUP_CONFLICT) {
                report();
                claim->hook_conflict = conflict;
            }
            return result;
        }
    }
    auto& plugin = **current;
    if (block) {
        if (!block_claim.multiplier) block_claim = {block, plugin.id};
        plugin.block_search_budget = block;
    }
    if (tile) {
        if (!tile_claim.multiplier) tile_claim = {tile, plugin.id};
        plugin.tile_search_budget = tile;
    }
    report();
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_path_search_quota(void* image, std::uint32_t multiplier, std::uint32_t grants,
                                                       RONModBasePathSearchQuotaClaimV1* claim) {
    if (multiplier <= RONMODBASE_PATH_SEARCH_STOCK_MULTIPLIER ||
        multiplier > RONMODBASE_PATH_SEARCH_MAX_MULTIPLIER || !grants)
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    const auto report = [&] {
        if (!claim) return;
        *claim = {};
        claim->increased_multiplier = state_->quota_search_budget.multiplier;
        claim->grants_per_frame = state_->quota_grants;
        if (state_->path_search_quota) state_->quota_search_budget.owner.copy(claim->owner, sizeof(claim->owner) - 1);
        state_->report_fixed_search_budgets(claim->fixed);
    };
    const auto policy_conflict = [&](std::string_view owner) {
        report();
        try { runtime_event(std::format("{} requested path search quota {}/{}; {} already owns a path budget",
                                      (*current)->id, multiplier, grants, owner)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    };
    if (state_->block_search_budget.multiplier) return policy_conflict(state_->block_search_budget.owner);
    if (state_->tile_search_budget.multiplier) return policy_conflict(state_->tile_search_budget.owner);
    if (state_->path_search_quota) {
        if (state_->quota_search_budget.multiplier != multiplier || state_->quota_grants != grants)
            return policy_conflict(state_->quota_search_budget.owner);
    } else {
        auto plans = path_search_budget::plans(reinterpret_cast<std::uintptr_t>(image));
        report();
        const auto result = try_queue_simulation_work(image, plans, path_search_budget::quota_state_id,
            &path_search_budget::quota_state, claim ? &claim->fixed.hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        state_->quota_search_budget = {multiplier, (*current)->id};
        state_->quota_grants = grants;
        state_->path_search_quota.emplace(grants, simulation_work::admitted_frame);
    }
    (*current)->path_search_quota = true;
    report();
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_army_mustering(void* image, std::uint32_t divisor, std::uint32_t maximum,
    RONModBaseArmyMusteringClaimV1* claim) {
    if (!divisor || maximum <= 12) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (claim) *claim = {};

    auto& effective = state_->army_mustering;
    if (!effective.population_per_unit) {
        auto group = army_mustering::plans(reinterpret_cast<std::uintptr_t>(image));
        const auto result = try_queue_simulation_work(image, group, {}, nullptr, claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        effective.population_per_unit = divisor;
        effective.maximum_units = maximum;
        (*current)->id.copy(effective.owner, sizeof(effective.owner) - 1);
    }
    if (claim) *claim = effective;
    if (divisor != effective.population_per_unit || maximum != effective.maximum_units) {
        try { runtime_event(std::format("{} requested army mustering {}/{}; {} owns {}/{}",
            (*current)->id, divisor, maximum, effective.owner, effective.population_per_unit, effective.maximum_units)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    (*current)->army_mustering = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_unit_path_slices(void* image, std::uint32_t allowance,
    RONModBaseUnitPathSlicesClaimV1* claim) {
    if (!allowance) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (claim) *claim = {};

    auto& effective = state_->unit_path_slices;
    if (!effective.allowance_per_frame) {
        auto group = unit_path_slices::plans(reinterpret_cast<std::uintptr_t>(image));
        const auto result = try_queue_simulation_work(image, group, unit_path_slices::state_id,
            &unit_path_slices::save_state, claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        effective.allowance_per_frame = allowance;
        (*current)->id.copy(effective.owner, sizeof(effective.owner) - 1);
    }
    if (claim) *claim = effective;
    if (allowance != effective.allowance_per_frame) {
        try { runtime_event(std::format("{} requested Unit path slices {}; {} owns {}",
            (*current)->id, allowance, effective.owner, effective.allowance_per_frame)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    (*current)->unit_path_slices = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_caravan_search_resumes(void* image, std::uint32_t attempts,
    std::uint32_t capacity, std::uint32_t idle, RONModBaseCaravanSearchResumesClaimV1* claim) {
    if (!attempts || capacity > caravan_search_resume::max_tracked_searches || (!capacity && idle))
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (claim) *claim = {};

    auto& effective = state_->caravan_search_resumes;
    if (!effective.attempts_per_frame) {
        auto plans = caravan_search_resume::plans(reinterpret_cast<std::uintptr_t>(image));
        // Tracking alone needs to observe the native search cleanup.
        const auto group = capacity ? std::span<HookRequest>(plans) : std::span<HookRequest>(plans).first(1);
        const auto result = try_queue_simulation_work(image, group, caravan_search_resume::state_id,
            &caravan_search_resume::save_state, claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        effective.attempts_per_frame = attempts;
        effective.tracked_searches = capacity;
        effective.idle_frames = idle;
        (*current)->id.copy(effective.owner, sizeof(effective.owner) - 1);
    }
    if (claim) *claim = effective;
    if (attempts != effective.attempts_per_frame || capacity != effective.tracked_searches || idle != effective.idle_frames) {
        try { runtime_event(std::format("{} requested caravan resume limits {}/{}/{}; {} owns {}/{}/{}",
            (*current)->id, attempts, capacity, idle, effective.owner, effective.attempts_per_frame,
            effective.tracked_searches, effective.idle_frames)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    (*current)->caravan_search_resumes = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_caravan_search_budget(void* image, std::uint32_t allowance,
    std::uint32_t minimum, RONModBaseCaravanSearchBudgetClaimV1* claim) {
    if (!minimum || minimum > caravan_search_budget::native_limit || minimum > allowance)
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (claim) *claim = {};

    if (!state_->caravan_search_budget) {
        auto plans = caravan_search_budget::plans(reinterpret_cast<std::uintptr_t>(image));
        const auto result = try_queue_simulation_work(image, plans, caravan_search_budget::state_id,
            &caravan_search_budget::save_state, claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        state_->caravan_search_budget.emplace(allowance, minimum);
        state_->caravan_allowance = allowance;
        state_->caravan_minimum = minimum;
        state_->caravan_budget_owner = (*current)->id;
    }
    if (claim) {
        claim->allowance_per_frame = state_->caravan_allowance;
        claim->minimum_slice = state_->caravan_minimum;
        state_->caravan_budget_owner.copy(claim->owner, sizeof(claim->owner) - 1);
    }
    if (allowance != state_->caravan_allowance || minimum != state_->caravan_minimum) {
        try { runtime_event(std::format("{} requested caravan search budget {}/{}; {} owns {}/{}",
            (*current)->id, allowance, minimum, state_->caravan_budget_owner, state_->caravan_allowance,
            state_->caravan_minimum)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    (*current)->caravan_search_budget = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_integer_random_mapping(void* image, std::uint32_t mapping,
                                                            RONModBaseHookConflictV1* conflict) {
    const bool cbp = mapping == RONMODBASE_INTEGER_RANDOM_CBP_ALPHA11;
    if (!cbp && mapping != RONMODBASE_INTEGER_RANDOM_MIXED_MULTIPLY_HIGH)
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    if (state_->integer_random_mapping != mapping) {
        const auto reserve = [&](auto plans) {
            // Different policies both reserve the integer scaling instructions.
            // Retain the first owner's plan and return its actual conflicting span.
            return try_queue_shared_group(image, plans, conflict);
        };
        const auto result = cbp ? reserve(random_ranges::cbp_alpha11_plans())
                                : reserve(random_ranges::mixed_multiply_high_plans());
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        state_->integer_random_mapping = mapping;
    }
    (*current)->integer_random_mapping = mapping;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_wide_region_candidates(void* image, RONModBaseHookConflictV1* conflict) {
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end() ||
        state_->integer_random_mapping != RONMODBASE_INTEGER_RANDOM_MIXED_MULTIPLY_HIGH)
        return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    const auto already_accepted = std::ranges::any_of(state_->plugins, [](const auto& plugin) {
        return plugin->wide_region_candidates;
    });
    if (!already_accepted) {
        auto plans = random_ranges::wide_region_candidate_plans(reinterpret_cast<std::uintptr_t>(image));
        const auto result = try_queue_shared_group(image, plans, conflict);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
    }
    (*current)->wide_region_candidates = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_weighted_region_choice(void* image, RONModBaseHookConflictV1* conflict) {
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end() ||
        state_->integer_random_mapping != RONMODBASE_INTEGER_RANDOM_MIXED_MULTIPLY_HIGH)
        return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    const auto already_accepted = std::ranges::any_of(state_->plugins, [](const auto& plugin) {
        return plugin->weighted_region_choice;
    });
    if (!already_accepted) {
        auto plans = random_ranges::weighted_region_choice_plans(reinterpret_cast<std::uintptr_t>(image));
        const auto result = try_queue_shared_group(image, plans, conflict);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
    }
    (*current)->weighted_region_choice = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_territory_border_opacity(void* image, std::uint32_t opacity,
                                                              RONModBaseTerritoryBorderOpacityClaimV1* claim) {
    if (opacity > UINT8_MAX) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    const auto report = [&](std::uint32_t value, std::string_view owner) {
        if (!claim) return;
        *claim = {};
        claim->opacity = value;
        owner.copy(claim->owner, sizeof(claim->owner) - 1);
    };
    auto& accepted = state_->territory_border_opacity;
    if (!accepted) {
        auto plan = territory_border::opacity_plan(static_cast<std::uint8_t>(opacity));
        RONModBaseHookConflictV1 conflict{};
        const auto result = try_queue_shared_group(image, std::span(&plan, 1), &conflict);
        if (result != RONMODBASE_HOOK_GROUP_OK) {
            if (result == RONMODBASE_HOOK_GROUP_CONFLICT)
                report(RONMODBASE_TERRITORY_BORDER_OPACITY_UNKNOWN, conflict.owner.owner);
            return result;
        }
        accepted = static_cast<std::uint8_t>(opacity);
        state_->territory_border_owner = (*current)->id;
    }

    report(*accepted, state_->territory_border_owner);
    if (*accepted == opacity) return RONMODBASE_HOOK_GROUP_OK;
    try { runtime_event(std::format("{} requested territory border opacity {}; {} owns opacity {}",
                                    (*current)->id, opacity, state_->territory_border_owner, *accepted)); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_CONFLICT;
}

std::uint32_t NativePlugins::request_territory_border_width(void* image, float multiplier,
    RONModBaseTerritoryBorderWidthClaimV1* claim) {
    if (claim) *claim = {};
    if (!(multiplier > 0) || !std::isfinite(multiplier)) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    auto& accepted = state_->territory_border_width;
    auto& owner = state_->territory_border_width_owner;
    if (!accepted) {
        auto plans = territory_border::width_plans(reinterpret_cast<std::uintptr_t>(image), multiplier != 1.0f);
        RONModBaseHookConflictV1 conflict{};
        const auto result = try_queue_shared_group(image, plans, &conflict);
        if (result != RONMODBASE_HOOK_GROUP_OK) {
            if (claim && result == RONMODBASE_HOOK_GROUP_CONFLICT) {
                claim->hook_conflict = conflict;
                std::string_view(conflict.owner.owner).copy(claim->owner, sizeof(claim->owner) - 1);
            }
            return result;
        }
        accepted = multiplier;
        owner = (*current)->id;
    }
    if (claim) {
        claim->multiplier = *accepted;
        owner.copy(claim->owner, sizeof(claim->owner) - 1);
    }
    if (*accepted == multiplier) return RONMODBASE_HOOK_GROUP_OK;
    try { runtime_event(std::format("{} requested territory border width {}; {} owns width {}",
                                    (*current)->id, multiplier, owner, *accepted)); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_CONFLICT;
}

std::uint32_t NativePlugins::request_wide_border_cleanup(void* image, RONModBaseHookConflictV1* conflict) {
    if (!preparing_plugin()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (state_->wide_border_cleanup) return RONMODBASE_HOOK_GROUP_OK;

    auto plans = border_cleanup::plans();
    const auto result = try_queue_shared_group(image, plans, conflict);
    state_->wide_border_cleanup = result == RONMODBASE_HOOK_GROUP_OK;
    return result;
}

std::uint32_t NativePlugins::request_wide_border_cache(void* image, RONModBaseHookConflictV1* conflict) {
    if (!preparing_plugin()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (state_->wide_border_cache) return RONMODBASE_HOOK_GROUP_OK;

    auto plans = border_cache::plans(reinterpret_cast<std::uintptr_t>(image));
    const auto result = try_queue_shared_group(image, plans, conflict);
    state_->wide_border_cache = result == RONMODBASE_HOOK_GROUP_OK;
    return result;
}

std::uint32_t NativePlugins::request_wide_border_morph(void* image, RONModBaseHookConflictV1* conflict) {
    if (!preparing_plugin()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (state_->wide_border_morph) return RONMODBASE_HOOK_GROUP_OK;

    const auto base = reinterpret_cast<std::uintptr_t>(image);
    auto plans = border_morph::plans(base);
    const auto append = [&](auto more) {
        plans.reserve(plans.size() + more.size());
        for (auto& plan : more) plans.push_back(std::move(plan));
    };
    append(border_morph_producers::plans(base));
    if (!state_->wide_border_geometry) append(border_geometry::plans(base));
    if (!state_->wide_border_cache) append(border_cache::plans(base));
    if (!state_->wide_border_cleanup) append(border_cleanup::plans());
    if (!state_->rectangular_terrain_surface) append(terrain_surface::plans(base));

    const auto result = try_queue_shared_group(image, plans, conflict);
    if (result != RONMODBASE_HOOK_GROUP_OK) return result;
    border_geometry::enable_wide_morph();
    border_cache::enable_wide_morph();
    state_->wide_border_morph = true;
    state_->wide_border_geometry = true;
    state_->wide_border_cache = true;
    state_->wide_border_cleanup = true;
    state_->rectangular_terrain_surface = true;
    return result;
}

std::uint32_t NativePlugins::request_wide_border_geometry(void* image, RONModBaseHookConflictV1* conflict) {
    if (!preparing_plugin()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (state_->wide_border_geometry) return RONMODBASE_HOOK_GROUP_OK;

    auto plans = border_geometry::plans(reinterpret_cast<std::uintptr_t>(image));
    const auto result = try_queue_shared_group(image, plans, conflict);
    state_->wide_border_geometry = result == RONMODBASE_HOOK_GROUP_OK;
    return result;
}

std::uint32_t NativePlugins::request_minimap_drag_center(void* image, RONModBaseHookConflictV1* conflict) {
    if (!preparing_plugin()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (state_->minimap_drag_center) return RONMODBASE_HOOK_GROUP_OK;
    if (!state_->local_map_render_image) {
        auto plans = minimap_drag::Dispatch::plans();
        const auto result = try_queue_shared_group(image, plans, conflict);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        state_->local_map_render_image = image;
    }
    state_->minimap_drag_center = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_local_colored_pings(void* image, RONModBaseHookConflictV1* conflict) {
    if (conflict) *conflict = {};
    if (!preparing_plugin()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (state_->local_colored_pings_image) return RONMODBASE_HOOK_GROUP_OK;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    auto color_plans = local_colored_pings::plans(base);
    std::vector<HookRequest> hooks;
    std::ranges::move(color_plans, std::back_inserter(hooks));
    if (!state_->simulation_state_queued) {
        auto lifecycle = state_->simulation_state.plans(base);
        std::ranges::move(lifecycle, std::back_inserter(hooks));
    }
    const auto status = try_queue_shared_group(image, hooks, conflict);
    if (status == RONMODBASE_HOOK_GROUP_OK) {
        state_->local_colored_pings_image = image;
        state_->simulation_state_queued = true;
    }
    return status;
}

std::uint32_t NativePlugins::register_local_hud_tick(void* image, const RONModBaseLocalHudListenerV1* listener,
    RONModBaseHookConflictV1* conflict) {
    if (!preparing_plugin()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (!listener || listener->size != sizeof(*listener) || !listener->tick) return RONMODBASE_HOOK_GROUP_REFUSED;
    auto& dispatch = state_->local_map_render;
    dispatch.add(*listener);
    try {
        if (state_->local_map_render_image) return RONMODBASE_HOOK_GROUP_OK;
        auto plans = minimap_drag::Dispatch::plans();
        const auto result = try_queue_shared_group(image, plans, conflict);
        if (result == RONMODBASE_HOOK_GROUP_OK) state_->local_map_render_image = image;
        else dispatch.remove_last();
        return result;
    } catch (...) {
        dispatch.remove_last();
        throw;
    }
}

std::uint32_t NativePlugins::request_minimap_zoom(void* image, std::uint32_t maximum_zoom,
                                               RONModBaseMinimapZoomClaimV1* claim) {
    if (maximum_zoom != 2 && maximum_zoom != 4 && maximum_zoom != 8) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (claim) *claim = {};
    if (!state_->minimap_zoom_limit) {
        std::string owner = (*current)->id;
        const auto base = reinterpret_cast<std::uintptr_t>(image);
        auto zoom_plans = minimap_zoom::plans(base, maximum_zoom);
        std::vector<HookRequest> plans;
        plans.reserve(zoom_plans.size() + 2);
        for (auto& plan : zoom_plans) {
            if (state_->minimap_lifecycle && plan.rva == minimap_lifecycle::init_rva) continue;
            if (state_->minimap_blip_filter && plan.rva == minimap_zoom::blip_rva) continue;
            plans.push_back(std::move(plan));
        }
        if (!state_->minimap_zoom_projection) {
            for (auto& plan : minimap_projection::plans(base)) plans.push_back(std::move(plan));
        }
        const auto result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        state_->minimap_zoom_projection = true;
        state_->minimap_lifecycle = true;
        state_->minimap_blip_filter = true;
        state_->minimap_zoom_limit = maximum_zoom;
        state_->minimap_zoom_owner = std::move(owner);
    }
    if (claim) {
        claim->maximum_zoom = state_->minimap_zoom_limit;
        state_->minimap_zoom_owner.copy(claim->owner, sizeof(claim->owner) - 1);
    }
    return state_->minimap_zoom_limit == maximum_zoom ? RONMODBASE_HOOK_GROUP_OK : RONMODBASE_HOOK_GROUP_CONFLICT;
}

std::uint32_t NativePlugins::register_map_target_input(void* image, const RONModBaseMapTargetListenerV1* listener,
    RONModBaseHookConflictV1* conflict) {
    if (!listener || listener->size != sizeof(*listener) || !listener->target) return RONMODBASE_HOOK_GROUP_REFUSED;
    if (!preparing_plugin()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    state_->map_targets.add(*listener);
    if (state_->map_targets_image) return RONMODBASE_HOOK_GROUP_OK;
    try {
        auto plans = map_target_input::Dispatch::plans(reinterpret_cast<std::uintptr_t>(image));
        const auto result = try_queue_shared_group(image, plans, conflict);
        if (result == RONMODBASE_HOOK_GROUP_OK) state_->map_targets_image = image;
        else state_->map_targets.remove_last();
        return result;
    } catch (...) {
        state_->map_targets.remove_last();
        throw;
    }
}

std::uint32_t NativePlugins::register_map_target_input_v2(void* image, const RONModBaseMapTargetListenerV2* listener,
    RONModBaseHookConflictV1* conflict) {
    if (conflict) *conflict = {};
    if (!listener || listener->size != sizeof(*listener) || !listener->arm || !listener->target)
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    state_->map_targets.add(*listener);
    try {
        if (!state_->map_targets_native_queued) {
            const auto base = reinterpret_cast<std::uintptr_t>(image);
            auto plans = state_->lifetime_plans(base);
            if (!state_->map_targets_image)
                std::ranges::move(map_target_input::Dispatch::plans(base), std::back_inserter(plans));
            plans.push_back(map_target_input::Dispatch::native_target_guard());
            if (!state_->group_append_queued) plans.push_back(group_append::plan());
            if (!state_->command_append_queued) plans.push_back(group_append::command_plan());
            const auto result = try_queue_shared_group(image, plans, conflict);
            if (result != RONMODBASE_HOOK_GROUP_OK) {
                state_->map_targets.remove_last();
                return result;
            }
            state_->map_targets_image = image;
            state_->map_targets_native_queued = true;
            state_->enable_lifetimes();
            state_->mark_group_append_queued(image);
            state_->mark_command_append_queued(image);
        }
        // The lifetime observer contributes to the simulation checksum even for a local listener.
        (*current)->object_lifetimes = true;
        return RONMODBASE_HOOK_GROUP_OK;
    } catch (...) {
        state_->map_targets.remove_last();
        throw;
    }
}

std::uint32_t NativePlugins::register_minimap_control(void* image, const RONModBaseMinimapControlV1* control,
    RONModBaseHookConflictV1* conflict, bool floating) {
    if (!control || control->size != sizeof(*control) || !control->click || !control->name ||
        !control->name_length || control->name_length > 63) return RONMODBASE_HOOK_GROUP_REFUSED;
    const std::wstring_view name(control->name, control->name_length);
    if (std::ranges::any_of(name, [](wchar_t ch) { return ch < 0x20; })) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    auto& dispatch = state_->minimap_categories;
    if (const auto* owner = dispatch.button_owner(name)) {
        if (conflict) {
            *conflict = {};
            owner->copy(conflict->owner.owner, sizeof(conflict->owner.owner) - 1);
        }
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }

    std::vector<HookRequest> plans;
    if (!state_->minimap_controls_image) {
        auto buttons = minimap_blip_filter::Dispatch::button_plans(reinterpret_cast<std::uintptr_t>(image));
        for (auto& plan : buttons) plans.push_back(std::move(plan));
    }
    if (control->hide && !state_->minimap_categories_image) {
        auto categories = minimap_blip_filter::Dispatch::plans();
        for (auto& plan : categories) plans.push_back(std::move(plan));
    }

    if (floating && !state_->minimap_floating_controls) {
        auto hit_paths = minimap_blip_filter::Dispatch::floating_button_plans(reinterpret_cast<std::uintptr_t>(image));
        for (auto& plan : hit_paths) plans.push_back(std::move(plan));
    }

    dispatch.add_button(name, *control, (*current)->id, floating);
    bool added_filter{};
    try {
        if (control->hide) {
            dispatch.add({sizeof(RONModBaseMinimapBlipFilterV1), control->context, control->hide});
            added_filter = true;
        }
        const auto result = plans.empty() ? RONMODBASE_HOOK_GROUP_OK : try_queue_shared_group(image, plans, conflict);
        if (result == RONMODBASE_HOOK_GROUP_OK) {
            state_->minimap_controls_image = image;
            if (floating) state_->minimap_floating_controls = true;
            if (added_filter) state_->minimap_categories_image = image;
            return result;
        }
        if (added_filter) dispatch.remove_last();
        dispatch.remove_button(name);
        return result;
    } catch (...) {
        if (added_filter) dispatch.remove_last();
        dispatch.remove_button(name);
        throw;
    }
}

std::uint32_t NativePlugins::register_minimap_marker_observer(void* image,
    const RONModBaseMinimapMarkerObserverV1* observer, RONModBaseHookConflictV1* conflict) {
    if (!observer || observer->size != sizeof(*observer) || !observer->observe) return RONMODBASE_HOOK_GROUP_REFUSED;
    if (!preparing_plugin()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    auto& dispatch = state_->minimap_categories;
    dispatch.add_observer(*observer);
    if (state_->minimap_marker_observation) return RONMODBASE_HOOK_GROUP_OK;
    try {
        std::vector<HookRequest> plans;
        if (!state_->minimap_categories_image) {
            auto categories = minimap_blip_filter::Dispatch::plans();
            plans.assign(std::make_move_iterator(categories.begin()), std::make_move_iterator(categories.end()));
        }
        plans.push_back(minimap_blip_filter::Dispatch::observation_plan(reinterpret_cast<std::uintptr_t>(image)));
        const auto result = try_queue_shared_group(image, plans, conflict);
        if (result == RONMODBASE_HOOK_GROUP_OK) {
            state_->minimap_categories_image = image;
            state_->minimap_marker_observation = true;
        } else {
            dispatch.remove_last_observer();
        }
        return result;
    } catch (...) {
        dispatch.remove_last_observer();
        throw;
    }
}

std::uint32_t NativePlugins::register_minimap_blip_filter(void* image, const RONModBaseMinimapBlipFilterV1* filter,
    RONModBaseHookConflictV1* conflict) {
    if (!filter || filter->size != sizeof(*filter) || !filter->hide) return RONMODBASE_HOOK_GROUP_REFUSED;
    if (!preparing_plugin()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    state_->minimap_categories.add(*filter);
    if (state_->minimap_categories_image) return RONMODBASE_HOOK_GROUP_OK;
    try {
        auto plans = minimap_blip_filter::Dispatch::plans();
        const auto result = try_queue_shared_group(image, plans, conflict);
        if (result == RONMODBASE_HOOK_GROUP_OK) state_->minimap_categories_image = image;
        else state_->minimap_categories.remove_last();
        return result;
    } catch (...) {
        state_->minimap_categories.remove_last();
        throw;
    }
}

std::uint32_t NativePlugins::request_minimap_blip_budget(void* image, std::uint32_t vertices,
    RONModBaseMinimapBlipBudgetClaimV1* claim) {
    if (vertices < 8 || vertices > 48000 || vertices % 4) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (claim) *claim = {};
    if (!state_->minimap_blip_budget) {
        std::string owner = (*current)->id;
        auto scan = minimap_zoom::raised_blip_scan_plans();
        std::vector<HookRequest> plans;
        plans.reserve(scan.size() + 1);
        for (auto& plan : scan) plans.push_back(std::move(plan));
        if (!state_->minimap_blip_filter) plans.push_back(minimap_zoom::blip_plan());
        const auto result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        state_->minimap_blip_budget = vertices;
        state_->minimap_blip_budget_owner = std::move(owner);
        state_->minimap_blip_filter = true;
        minimap_zoom::set_blip_budget(reinterpret_cast<std::uintptr_t>(image), vertices);
    }
    if (claim) {
        claim->vertices_per_layer = state_->minimap_blip_budget;
        state_->minimap_blip_budget_owner.copy(claim->owner, sizeof(claim->owner) - 1);
    }
    return state_->minimap_blip_budget == vertices ? RONMODBASE_HOOK_GROUP_OK : RONMODBASE_HOOK_GROUP_CONFLICT;
}

std::uint32_t NativePlugins::request_forwarded_order_feedback(void* image, RONModBaseHookConflictV1* conflict) {
    if (conflict) *conflict = {};
    if (std::ranges::none_of(state_->plugins, [](const auto& plugin) { return plugin->submitting; }))
        return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (state_->command_feedback_queued) return RONMODBASE_HOOK_GROUP_OK;

    auto sound = command_feedback::plans();
    std::vector<HookRequest> plans;
    std::ranges::move(sound, std::back_inserter(plans));
    const bool install_decoder = !state_->command_decoder_queued;
    if (install_decoder) {
        auto decoder = host_commands::plans(reinterpret_cast<std::uintptr_t>(image), {});
        std::ranges::move(decoder, std::back_inserter(plans));
    }
    const auto result = try_queue_shared_group(image, plans, conflict);
    if (result != RONMODBASE_HOOK_GROUP_OK) return result;
    if (install_decoder) {
        host_commands::require_extended_decoder(false);
        state_->command_decoder_queued = true;
    }
    state_->command_feedback_queued = true;
    command_feedback::enable();
    return result;
}

std::uint32_t NativePlugins::request_selection_overflow(void* image, std::uint32_t maximum_extra,
    RONModBaseSelectionOverflowClaimV1* claim) {
    if (claim) *claim = {};
    if (!maximum_extra || maximum_extra > RONMODBASE_SELECTION_OVERFLOW_MAX_EXTRA)
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    auto& effective = state_->selection_overflow;
    if (!effective) {
        auto plans = selection_orders_service::plans(reinterpret_cast<std::uintptr_t>(image), maximum_extra,
            !state_->command_turn_queued, !state_->command_capture_queued, !state_->group_append_queued,
            !state_->command_append_queued);
        const auto result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        effective = maximum_extra;
        state_->selection_overflow_owner = (*current)->id;
        state_->mark_group_append_queued(image);
        state_->mark_command_append_queued(image);
        state_->command_turn_queued = true;
        state_->command_capture_queued = true;
    }
    if (claim) {
        claim->maximum_extra = effective;
        state_->selection_overflow_owner.copy(claim->owner, sizeof(claim->owner) - 1);
    }
    if (maximum_extra != effective) return RONMODBASE_HOOK_GROUP_CONFLICT;
    (*current)->selection_overflow = effective;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::reserve_native_group_order_hooks(void* image, bool capture,
    RONModBaseHookConflictV1* conflict) {
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    auto hooks = state_->lifetime_plans(base);
    if (!state_->command_turn_queued)
        std::ranges::move(selection_orders_service::outbox_plans(
            base, !state_->group_append_queued, !state_->command_append_queued),
            std::back_inserter(hooks));
    if (capture && !state_->command_capture_queued)
        std::ranges::move(selection_orders_service::capture_plans(base), std::back_inserter(hooks));
    if (!hooks.empty()) {
        const auto status = try_queue_shared_group(image, hooks, conflict);
        if (status != RONMODBASE_HOOK_GROUP_OK) return status;
    }
    state_->enable_lifetimes();
    state_->mark_group_append_queued(image);
    state_->mark_command_append_queued(image);
    state_->command_turn_queued = true;
    state_->command_capture_queued |= capture;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::register_native_group_order_capture(void* image,
    const RONModBaseNativeGroupCaptureListenerV1* listener, RONModBaseHookConflictV1* conflict) {
    if (conflict) *conflict = {};
    if (!listener || listener->size != sizeof(*listener) || !listener->armed || !listener->capture)
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    auto& dispatch = state_->native_group_order_turn;
    dispatch.add_capture(*listener);
    try {
        const auto status = reserve_native_group_order_hooks(image, true, conflict);
        if (status != RONMODBASE_HOOK_GROUP_OK) {
            dispatch.remove_last_capture();
            return status;
        }
    } catch (...) {
        dispatch.remove_last_capture();
        throw;
    }
    (*current)->object_lifetimes = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::register_native_group_order_turn(void* image,
    const RONModBaseNativeGroupOrderListenerV1* listener, RONModBaseHookConflictV1* conflict) {
    if (conflict) *conflict = {};
    if (!listener || listener->size != sizeof(*listener) || !listener->turn) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    auto& dispatch = state_->native_group_order_turn;
    dispatch.add(*listener);
    try {
        const auto status = reserve_native_group_order_hooks(image, false, conflict);
        if (status != RONMODBASE_HOOK_GROUP_OK) {
            dispatch.remove_last();
            return status;
        }
    } catch (...) {
        dispatch.remove_last();
        throw;
    }
    (*current)->object_lifetimes = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_named_selection_spells(void* image, replay_playback::CurrentSession session,
    RONModBaseReplayCommandConflictV1* conflict) {
    if (conflict) *conflict = {};
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end() || !state_->selection_overflow) return RONMODBASE_REPLAY_COMMAND_UNAVAILABLE;
    if (state_->named_selection_spells_queued) {
        (*current)->object_lifetimes = true;
        return RONMODBASE_REPLAY_COMMAND_OK;
    }

    const auto base = reinterpret_cast<std::uintptr_t>(image);
    auto plans = selection_named_spells::plans(base);
    std::ranges::move(state_->lifetime_plans(base), std::back_inserter(plans));
    const auto& command = selection_named_spells::registration();
    const host_commands::Registration entry{static_cast<std::uint8_t>(command.kind),
        static_cast<std::uint8_t>(command.version), nullptr, nullptr, {}, false, command, true};
    const auto result = register_command(image, session, entry, conflict, std::move(plans));
    if (result == RONMODBASE_REPLAY_COMMAND_OK) {
        state_->enable_lifetimes();
        (*current)->object_lifetimes = true;
        state_->named_selection_spells_queued = true;

        // Optional UI hooks leave synchronized spell admission intact if another owner claims a site.
        const auto queue_optional = [&](auto make_plans, const char* name) {
            try {
                auto hooks = make_plans(base);
                try_queue_shared_group(image, hooks);
            } catch (const std::exception& error) {
                try { runtime_event(std::format("Named spell {} unavailable: {}", name, error.what())); }
                catch (...) {}
            }
        };
        queue_optional(selection_named_spells::tooltip_plans, "tooltip");
        queue_optional(selection_named_spells::tooltip_mana_plans, "tooltip mana");
        queue_optional(selection_named_spells::activation_plans, "activation");
        queue_optional(selection_named_spells::option_plans, "options");
    }
    return result;
}

std::uint32_t NativePlugins::request_named_selection_area_spell(void* image, replay_playback::CurrentSession session,
    RONModBaseReplayCommandConflictV1* conflict) {
    if (conflict) *conflict = {};
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end() || !state_->named_selection_spells_queued)
        return RONMODBASE_REPLAY_COMMAND_UNAVAILABLE;
    if (state_->named_selection_area_spell_queued) {
        (*current)->object_lifetimes = true;
        return RONMODBASE_REPLAY_COMMAND_OK;
    }

    auto guards = selection_named_spells::area_plans(reinterpret_cast<std::uintptr_t>(image));
    std::vector<HookRequest> plans(std::make_move_iterator(guards.begin()), std::make_move_iterator(guards.end()));
    const auto& command = selection_named_spells::area_registration();
    const host_commands::Registration entry{static_cast<std::uint8_t>(command.kind),
        static_cast<std::uint8_t>(command.version), nullptr, nullptr, {}, false, command, true};
    const auto result = register_command(image, session, entry, conflict, std::move(plans));
    if (result == RONMODBASE_REPLAY_COMMAND_OK) {
        (*current)->object_lifetimes = true;
        state_->named_selection_area_spell_queued = true;
    }
    return result;
}

std::uint32_t NativePlugins::request_selection_group_spells(void* image, replay_playback::CurrentSession session,
    RONModBaseReplayCommandConflictV1* conflict) {
    if (conflict) *conflict = {};
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end() || !state_->named_selection_spells_queued)
        return RONMODBASE_REPLAY_COMMAND_UNAVAILABLE;
    if (state_->selection_group_spells_queued) {
        (*current)->object_lifetimes = true;
        return RONMODBASE_REPLAY_COMMAND_OK;
    }

    const auto& command = selection_named_spells::group_registration();
    const host_commands::Registration entry{static_cast<std::uint8_t>(command.kind),
        static_cast<std::uint8_t>(command.version), nullptr, nullptr, {}, false, command, true};
    const auto result = register_command(image, session, entry, conflict,
        selection_named_spells::group_plans(reinterpret_cast<std::uintptr_t>(image)));
    if (result == RONMODBASE_REPLAY_COMMAND_OK) {
        (*current)->object_lifetimes = true;
        state_->selection_group_spells_queued = true;
    }
    return result;
}

std::uint32_t NativePlugins::request_minimap_box_selection(void* image, RONModBaseHookConflictV1* conflict) {
    if (!preparing_plugin()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (state_->minimap_box_selection) return RONMODBASE_HOOK_GROUP_OK;
    auto gesture_plans = minimap_selection::plans(reinterpret_cast<std::uintptr_t>(image));
    std::vector<HookRequest> plans;
    plans.reserve(gesture_plans.size() + 1);
    for (auto& plan : gesture_plans) plans.push_back(std::move(plan));
    if (!state_->minimap_lifecycle) plans.push_back(minimap_lifecycle::init_plan());
    const auto result = try_queue_shared_group(image, plans, conflict);
    if (result == RONMODBASE_HOOK_GROUP_OK) {
        state_->minimap_lifecycle = true;
        state_->minimap_box_selection = true;
    }
    return result;
}

std::uint32_t NativePlugins::request_minimap_zoom_projection(void* image, RONModBaseHookConflictV1* conflict) {
    if (!preparing_plugin()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (state_->minimap_zoom_projection) return RONMODBASE_HOOK_GROUP_OK;
    auto plans = minimap_projection::plans(reinterpret_cast<std::uintptr_t>(image));
    const auto result = try_queue_shared_group(image, plans, conflict);
    state_->minimap_zoom_projection = result == RONMODBASE_HOOK_GROUP_OK;
    return result;
}

std::uint32_t NativePlugins::request_nuke_screen_effects(void* image, std::uint32_t policy,
    RONModBaseNukeScreenEffectsClaimV1* claim) {
    if (claim) *claim = {};
    if (policy != RONMODBASE_NUKE_SCREEN_EFFECTS_STOCK && policy != RONMODBASE_NUKE_SCREEN_EFFECTS_VISIBLE_ONLY)
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    auto& effective = state_->nuke_screen_effects_policy;
    if (!effective) {
        auto plans = nuke_screen_effects::plans(reinterpret_cast<std::uintptr_t>(image),
            policy == RONMODBASE_NUKE_SCREEN_EFFECTS_VISIBLE_ONLY);
        const auto result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        effective = policy;
        state_->nuke_screen_effects_owner = (*current)->id;
    }
    if (claim) {
        claim->policy = effective;
        state_->nuke_screen_effects_owner.copy(claim->owner, sizeof(claim->owner) - 1);
    }
    return effective == policy ? RONMODBASE_HOOK_GROUP_OK : RONMODBASE_HOOK_GROUP_CONFLICT;
}

std::uint32_t NativePlugins::request_audio_backend(void* image, std::uint32_t backend,
    RONModBaseAudioBackendClaimV1* claim) {
    if (claim) *claim = {};
    if (backend != RONMODBASE_AUDIO_BACKEND_STOCK && backend != RONMODBASE_AUDIO_BACKEND_XASL)
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    auto& effective = state_->audio_backend;
    if (!effective) {
        auto plan = audio_backend::plan(reinterpret_cast<std::uintptr_t>(image), backend == RONMODBASE_AUDIO_BACKEND_XASL);
        const auto result = try_queue_shared_group(image, std::span(&plan, 1), claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        effective = backend;
        state_->audio_backend_owner = (*current)->id;
    }
    if (claim) {
        claim->backend = effective;
        state_->audio_backend_owner.copy(claim->owner, sizeof(claim->owner) - 1);
    }
    return effective == backend ? RONMODBASE_HOOK_GROUP_OK : RONMODBASE_HOOK_GROUP_CONFLICT;
}

std::uint32_t NativePlugins::request_minimap_mountain_style(void* image, std::uint32_t style,
                                                           RONModBaseHookConflictV1* conflict) {
    if (style != RONMODBASE_MINIMAP_MOUNTAINS_FLAT) return RONMODBASE_HOOK_GROUP_REFUSED;
    if (!preparing_plugin()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (state_->flat_minimap_mountains) return RONMODBASE_HOOK_GROUP_OK;

    auto plan = minimap_mountains::flat_plan(reinterpret_cast<std::uintptr_t>(image));
    const auto result = try_queue_shared_group(image, std::span(&plan, 1), conflict);
    state_->flat_minimap_mountains = result == RONMODBASE_HOOK_GROUP_OK;
    return result;
}

std::uint32_t NativePlugins::request_fast_mountain_placement(void* image, RONModBaseHookConflictV1* conflict) {
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    if (!state_->fast_mountain_placement) {
        auto plans = mountain_placement::plans(reinterpret_cast<std::uintptr_t>(image));
        const auto result = try_queue_shared_group(image, plans, conflict);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        state_->fast_mountain_placement = true;
    }
    (*current)->fast_mountain_placement = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_wide_mountain_point_indices(void* image, RONModBaseHookConflictV1* conflict) {
    if (!preparing_plugin()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (state_->wide_mountain_point_image) return RONMODBASE_HOOK_GROUP_OK;

    auto plans = state_->mountain_points.plans();
    const auto result = try_queue_shared_group(image, plans, conflict);
    if (result == RONMODBASE_HOOK_GROUP_OK) state_->wide_mountain_point_image = image;
    return result;
}

std::uint32_t NativePlugins::request_terrain_picking(void* image, RONModBaseHookConflictV1* conflict) {
    if (!preparing_plugin()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (state_->terrain_picking) return RONMODBASE_HOOK_GROUP_OK;

    auto plans = terrain_picking::plans(reinterpret_cast<std::uintptr_t>(image));
    const auto result = try_queue_shared_group(image, plans, conflict);
    state_->terrain_picking = result == RONMODBASE_HOOK_GROUP_OK;
    return result;
}

std::uint32_t NativePlugins::request_rectangular_terrain_surface(void* image, RONModBaseHookConflictV1* conflict) {
    if (!preparing_plugin()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (state_->rectangular_terrain_surface) return RONMODBASE_HOOK_GROUP_OK;

    auto plans = terrain_surface::plans(reinterpret_cast<std::uintptr_t>(image));
    const auto result = try_queue_shared_group(image, plans, conflict);
    state_->rectangular_terrain_surface = result == RONMODBASE_HOOK_GROUP_OK;
    return result;
}

std::uint32_t NativePlugins::request_edge_canal_guard(void* image, RONModBaseHookConflictV1* conflict) {
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    const auto already_accepted = std::ranges::any_of(state_->plugins, [](const auto& plugin) {
        return plugin->edge_canal_guard;
    });
    if (!already_accepted) {
        auto plans = world_generation::edge_canal_guard_plans(reinterpret_cast<std::uintptr_t>(image));
        const auto result = try_queue_shared_group(image, plans, conflict);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
    }
    (*current)->edge_canal_guard = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_large_world_resource_assignment(void* image, RONModBaseHookConflictV1* conflict) {
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    const auto already_accepted = std::ranges::any_of(state_->plugins, [](const auto& plugin) {
        return plugin->large_world_resource_assignment;
    });
    if (!already_accepted) {
        auto plans = world_generation::large_world_resource_assignment_plans();
        const auto result = try_queue_shared_group(image, plans, conflict);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
    }
    (*current)->large_world_resource_assignment = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::register_world_generator(void* image, const RONModBaseWorldGeneratorV1* generator,
                                                       RONModBaseHookConflictV1* conflict) {
    if (!generator || generator->size != sizeof(*generator) || !generator->generate)
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    if (const auto* owner = state_->world_generator_owner) {
        if (conflict) {
            *conflict = {};
            owner->id.copy(conflict->owner.owner, sizeof(conflict->owner.owner) - 1);
        }
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    auto plans = state_->world_generation.plans(reinterpret_cast<std::uintptr_t>(image));
    const auto result = try_queue_shared_group(image, plans, conflict);
    if (result != RONMODBASE_HOOK_GROUP_OK) return result;
    state_->world_generator_owner = current->get();
    state_->world_generator_image = image;
    state_->world_generator = *generator;
    (*current)->world_generator = true;
    return result;
}

std::uint32_t NativePlugins::request_gather_edge_refresh(void* image, std::uint32_t interval,
    RONModBaseGatherEdgeRefreshClaimV1* claim) {
    if (!interval) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (claim) *claim = {};

    if (!state_->gather_edge_interval) {
        std::vector<HookRequest> plans;
        if (!(state_->generated_ground & RONMODBASE_GENERATED_GROUND_CLEAR_ROCK_TREES))
            plans.push_back(gather_edge_refresh::plan());
        if (!state_->simulation_frame_queued) plans.push_back(SimulationDispatch::plan());
        const auto result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        state_->simulation_frame_queued = true;
        state_->gather_edge_interval = interval;
        state_->gather_edge_owner = (*current)->id;
        state_->simulation.enable_gather_edge_refresh(interval);
    }
    if (claim) {
        claim->interval_frames = state_->gather_edge_interval;
        state_->gather_edge_owner.copy(claim->owner, sizeof(claim->owner) - 1);
    }
    if (interval != state_->gather_edge_interval) {
        try { runtime_event(std::format("{} requested gather-edge refresh every {} frames; {} owns {} frames",
             (*current)->id, interval, state_->gather_edge_owner, state_->gather_edge_interval)); }
        catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    (*current)->gather_edge_refresh = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_generated_ground(void* image, std::uint32_t rule,
                                                      RONModBaseHookConflictV1* conflict) {
    constexpr std::array single_sites{world_ground::river_plan, world_ground::beach_plan, world_ground::footprint_plan,
                                      world_generation::hidden_tree_cleanup_plan};
    constexpr std::array single_rules{RONMODBASE_GENERATED_GROUND_RIVER, RONMODBASE_GENERATED_GROUND_PRESERVE_BEACH,
                                      RONMODBASE_GENERATED_GROUND_PRESERVE_FOOTPRINT,
                                      RONMODBASE_GENERATED_GROUND_CLEAR_HIDDEN_TREES};
    const auto single = std::ranges::find(single_rules, rule);
    if (rule != RONMODBASE_GENERATED_GROUND_COAST && rule != RONMODBASE_GENERATED_GROUND_PERSIST &&
        rule != RONMODBASE_GENERATED_GROUND_CLEAR_ORPHANED_FOREST_BLOCKS &&
        rule != RONMODBASE_GENERATED_GROUND_CLEAR_ROCK_TREES && single == single_rules.end())
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    if (!(state_->generated_ground & rule)) {
        const auto base = reinterpret_cast<std::uintptr_t>(image);
        const auto queue = [&](auto plans) { return try_queue_shared_group(image, plans, conflict); };
        if (rule == RONMODBASE_GENERATED_GROUND_CLEAR_ROCK_TREES) {
            if (!state_->world_generator_owner) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
            std::vector<HookRequest> plans{world_generation::mountain_tree_cleanup_guard()};
            if (!state_->gather_edge_interval) plans.push_back(gather_edge_refresh::plan());
            if (!state_->simulation_frame_queued) plans.push_back(SimulationDispatch::plan());
            const auto result = queue(plans);
            if (result != RONMODBASE_HOOK_GROUP_OK) return result;
            state_->simulation_frame_queued = true;
        } else if (rule == RONMODBASE_GENERATED_GROUND_PERSIST) {
            if (!state_->simulation_state_queued) {
                const auto result = queue(state_->simulation_state.plans(base));
                if (result != RONMODBASE_HOOK_GROUP_OK) return result;
                state_->simulation_state_queued = true;
            }
            state_->simulation_state.enable_ground_checkpoint(base);
            try {
                auto overlay_plans = SimulationStateDispatch::ground_overlay_plans();
                if (try_queue_shared_group(image, overlay_plans) != RONMODBASE_HOOK_GROUP_OK)
                    runtime_event("Saved coast overlays: a prior hook owner prevents rebuilding");
            } catch (const std::exception& error) {
                runtime_event(error.what());
            }
        } else {
            const auto result = rule == RONMODBASE_GENERATED_GROUND_COAST ? queue(world_ground::coast_plans(base))
                : rule == RONMODBASE_GENERATED_GROUND_CLEAR_ORPHANED_FOREST_BLOCKS ? queue(world_generation::orphaned_forest_plans())
                : queue(std::array{single_sites[single - single_rules.begin()](base)});
            if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        }
        state_->generated_ground |= rule;
    }
    (*current)->generated_ground |= rule;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::register_generated_oil_policy(std::wstring_view name,
    const RONModBaseGeneratedOilPolicyV1* policy, RONModBaseHookConflictV1* conflict) {
    if (!policy || policy->size != sizeof(*policy) || !policy->choose || name.empty() || name.size() > 63 ||
        std::ranges::any_of(name, [](wchar_t ch) { return ch < 0x20; }))
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    const auto existing = state_->oil_policy_owners.find(name);
    if (existing != state_->oil_policy_owners.end()) {
        if (conflict) {
            *conflict = {};
            existing->second->id.copy(conflict->owner.owner, sizeof(conflict->owner.owner) - 1);
        }
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    const auto encoded = utf8(name);
    if (encoded.empty()) return RONMODBASE_HOOK_GROUP_REFUSED;

    const auto [owner, inserted] = state_->oil_policy_owners.emplace(name, current->get());
    try {
        const auto [entry, added] = state_->oil_policies.emplace(name, *policy);
        try {
            (*current)->oil_policy_names.insert(encoded);
        } catch (...) {
            state_->oil_policies.erase(entry);
            throw;
        }
    } catch (...) {
        state_->oil_policy_owners.erase(owner);
        throw;
    }
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_generated_forest_filter(void* image, std::wstring_view name,
    const std::uint8_t* mask, std::uint32_t bytes, RONModBaseHookConflictV1* conflict) {
    if (name.empty() || name.size() > 63 || std::ranges::any_of(name, [](wchar_t ch) { return ch < 0x20; }) ||
        !mask || bytes != RONMODBASE_FOREST_FILTER_BYTES ||
        std::ranges::none_of(std::span(mask, bytes), [](auto byte) { return byte != 0; }))
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    const auto encoded = utf8(name);
    if (encoded.empty()) return RONMODBASE_HOOK_GROUP_REFUSED;
    if (!state_->forest_filter_queued) {
        std::array plans{world_generation::forest_filter_plan(reinterpret_cast<std::uintptr_t>(image))};
        const auto result = try_queue_shared_group(image, plans, conflict);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        state_->forest_filter_queued = true;
    }
    auto& combined = state_->forest_filters[std::wstring(name)];
    auto& requested = (*current)->forest_filters[encoded];
    for (std::size_t i = 0; i < combined.size(); ++i) {
        combined[i] |= mask[i];
        requested[i] |= mask[i];
    }
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::request_terrain_blend_rule(void* image, std::uint32_t rule,
                                                       RONModBaseHookConflictV1* conflict) {
    if (rule != RONMODBASE_TERRAIN_BLEND_COAST_ANY_FERTILE) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (!state_->coast_any_fertile) {
        auto plans = terrain_blends::coast_any_fertile_plans();
        const auto result = try_queue_shared_group(image, plans, conflict);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        state_->coast_any_fertile = true;
    }
    (*current)->coast_any_fertile = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::register_tree_variants(void* image, std::wstring_view name,
    const RONModBaseTreeVariantV1* variants, std::uint32_t count, RONModBaseHookConflictV1* conflict) {
    if (!variants || !count || count > 32 || name.empty() || name.size() > 63 ||
        std::ranges::any_of(name, [](wchar_t ch) { return ch < 0x20; }))
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (const auto owner = state_->tree_visual_owners.find(name); owner != state_->tree_visual_owners.end()) {
        if (conflict) {
            *conflict = {};
            owner->second->id.copy(conflict->owner.owner, sizeof(conflict->owner.owner) - 1);
        }
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }
    tree_visuals::Profile profile{};
    if (!tree_visuals::read_profile(profile, {variants, count})) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto owner = state_->tree_visual_owners.emplace(name, current->get()).first;
    try {
        const auto entry = state_->tree_visuals.profiles.emplace(name, std::move(profile)).first;
        try {
            if (state_->tree_visual_image) return RONMODBASE_HOOK_GROUP_OK;
            auto plans = tree_visuals::Dispatch::plans(reinterpret_cast<std::uintptr_t>(image));
            const auto result = try_queue_shared_group(image, plans, conflict);
            if (result == RONMODBASE_HOOK_GROUP_OK) {
                state_->tree_visual_image = image;
                return result;
            }
            state_->tree_visuals.profiles.erase(entry);
            state_->tree_visual_owners.erase(owner);
            return result;
        } catch (...) {
            state_->tree_visuals.profiles.erase(entry);
            throw;
        }
    } catch (...) {
        state_->tree_visual_owners.erase(owner);
        throw;
    }
}

std::uint32_t NativePlugins::request_terrain_neighbor_blend(void* image, std::wstring_view name,
                                                          RONModBaseHookConflictV1* conflict) {
    if (name.empty() || name.size() > 63 || std::ranges::any_of(name, [](wchar_t ch) { return ch < 0x20; }))
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    const auto encoded = utf8(name);
    if (encoded.empty()) return RONMODBASE_HOOK_GROUP_REFUSED;
    auto& names = (*current)->terrain_neighbor_tilesets;
    const auto [plugin_entry, added] = names.insert(encoded);
    if (!added) return RONMODBASE_HOOK_GROUP_OK;
    auto& tilesets = state_->terrain_neighbor_blend.tilesets;
    try {
        const auto [entry, first_for_name] = tilesets.emplace(name);
        if (!first_for_name || state_->terrain_neighbor_blend_image) return RONMODBASE_HOOK_GROUP_OK;

        try {
            auto plans = terrain_blends::NeighborBlend::plans(reinterpret_cast<std::uintptr_t>(image));
            const auto result = try_queue_shared_group(image, plans, conflict);
            if (result == RONMODBASE_HOOK_GROUP_OK) {
                state_->terrain_neighbor_blend_image = image;
                return result;
            }
            tilesets.erase(entry);
            names.erase(plugin_entry);
            return result;
        } catch (...) {
            tilesets.erase(entry);
            throw;
        }
    } catch (...) {
        names.erase(plugin_entry);
        throw;
    }
}

std::uint32_t NativePlugins::request_smoke_underlay_guard(void* image, RONModBaseHookConflictV1* conflict) {
    if (!preparing_plugin()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (state_->smoke_underlay_guard) return RONMODBASE_HOOK_GROUP_OK;

    auto plans = smoke_underlay::plans(reinterpret_cast<std::uintptr_t>(image));
    const auto result = try_queue_shared_group(image, plans, conflict);
    state_->smoke_underlay_guard = result == RONMODBASE_HOOK_GROUP_OK;
    return result;
}

std::uint32_t NativePlugins::request_terrain_transition_budget(void* image, std::uint32_t limit,
                                                               RONModBaseTerrainTransitionBudgetClaimV1* claim) {
    if (limit > TerrainTransitionBudget::max_limit) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    const auto report = [&](std::uint32_t value, std::string_view owner) {
        if (!claim) return;
        *claim = {};
        claim->limit = value;
        owner.copy(claim->owner, sizeof(claim->owner) - 1);
    };
    auto& accepted = state_->terrain_transition_limit;
    if (!accepted) {
        auto plan = state_->terrain_transition.plan();
        RONModBaseHookConflictV1 conflict{};
        const auto result = try_queue_shared_group(image, std::span(&plan, 1), &conflict);
        if (result != RONMODBASE_HOOK_GROUP_OK) {
            if (result == RONMODBASE_HOOK_GROUP_CONFLICT)
                report(RONMODBASE_TERRAIN_TRANSITION_BUDGET_UNKNOWN, conflict.owner.owner);
            return result;
        }
        accepted = limit;
        state_->terrain_transition_owner = (*current)->id;
    }

    report(*accepted, state_->terrain_transition_owner);
    if (*accepted == limit) return RONMODBASE_HOOK_GROUP_OK;
    try { runtime_event(std::format("{} requested terrain transition limit {}; {} owns limit {}",
                                    (*current)->id, limit, state_->terrain_transition_owner, *accepted)); }
    catch (...) {}
    return RONMODBASE_HOOK_GROUP_CONFLICT;
}

std::uint32_t NativePlugins::try_queue_simulation_work(void* image, std::span<HookRequest> work_hooks,
    std::string_view state_id, const RONModBaseSimulationStateV1* checkpoint, RONModBaseHookConflictV1* conflict) {
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    std::vector<HookRequest> plans;
    const auto append = [&](auto&& group) {
        for (auto& plan : group) plans.push_back(std::move(plan));
    };
    append(work_hooks);
    if (!state_->command_package_image) plans.push_back(state_->command_packages.plan());
    if (!state_->simulation_work_queued) {
        append(SimulationDispatch::work_plans(base));
        append(SimulationDispatch::script_work_plans(base));
    }
    if (checkpoint) {
        if (!state_->simulation_state_queued) append(state_->simulation_state.plans(base));
        if (!state_->simulation_recovery_queued) append(SimulationStateDispatch::recovery_plans(base));
        state_->simulation_state.subscribe(state_id, *checkpoint, SimulationStateDispatch::CheckpointRequirement::required_for_recovery);
    }
    std::uint32_t result{};
    try { result = try_queue_shared_group(image, plans, conflict); }
    catch (...) {
        if (checkpoint) state_->simulation_state.remove_last();
        throw;
    }
    if (result != RONMODBASE_HOOK_GROUP_OK) {
        if (checkpoint) state_->simulation_state.remove_last();
        return result;
    }
    state_->command_package_image = image;
    state_->simulation_work_queued = true;
    if (checkpoint) {
        state_->simulation_state_queued = true;
        state_->simulation_recovery_queued = true;
    }
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::try_queue_shared_group(void* image, std::span<HookRequest> hooks,
                                                   RONModBaseHookConflictV1* conflict) {
    auto& target = state_->image_for(image);
    for (std::size_t index = 0; index < hooks.size(); ++index) {
        const auto& hook = hooks[index];
        for (const auto& plan : target.plans) {
            if (!ranges_overlap(plan.rva, plan.expected.size(), hook.rva, hook.expected.size())) continue;
            if (plan.kind == HookKind::guard && plan.allow_sharing &&
                hook.kind == HookKind::guard && hook.allow_sharing &&
                compatible_byte_guards(plan.rva, plan.expected, hook.rva, hook.expected)) continue;
            const HookRange range{"", plan.rva, static_cast<std::uint32_t>(plan.expected.size()),
                                  plan.name, plan.feature_id, plan.owner, plan.kind, 0};
            return State::report_conflict(target, range, hook, static_cast<std::uint32_t>(index),
                                          conflict, RONMODBASE_HOOK_PLANNED);
        }
    }
    target.manager->validate(hooks);
    target.plans.reserve(target.plans.size() + hooks.size());
    for (auto& hook : hooks) target.plans.push_back(std::move(hook));
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::try_queue_xml_path(void* image, bool exact, bool textures) {
    auto plans = state_->xml_path_plans(exact, textures);
    if (plans.empty()) return RONMODBASE_HOOK_GROUP_OK;
    const auto result = try_queue_shared_group(image, plans);
    if (result != RONMODBASE_HOOK_GROUP_OK) return result;
    state_->mark_xml_path_queued(exact, textures);
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::subscribe_xml_path(void* image, RONModBaseResolveXmlPathV1Fn resolve) {
    if (!resolve) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    const auto result = try_queue_xml_path(image, false);
    if (result != RONMODBASE_HOOK_GROUP_OK) return result;
    return state_->xml_paths.subscribe((*current)->id, resolve)
        ? RONMODBASE_HOOK_GROUP_OK : RONMODBASE_HOOK_GROUP_REFUSED;
}

std::uint32_t NativePlugins::claim_xml_paths(void* image, std::span<const RONModBaseXmlPathClaimV1> paths,
                                           RONModBaseXmlPathConflictV1* conflict, bool textures, bool share_identical_content) {
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    return state_->xml_paths.claim((*current)->id, paths, conflict, [this, image, textures] {
        return try_queue_xml_path(image, true, textures);
    }, textures, share_identical_content ? XmlPathDispatch::ExistingRoute::same_content : XmlPathDispatch::ExistingRoute::conflict);
}

std::uint32_t NativePlugins::claim_map_style_label(void* image, std::uint32_t id, const wchar_t* key,
                                                  const wchar_t* label, RONModBaseMapStyleLabelConflictV1* conflict) {
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    return state_->xml_paths.claim_map_label((*current)->id, id, key, label, conflict, [this, image, conflict] {
        auto plan = XmlPathDispatch::category_label_plan();
        return try_queue_shared_group(image, std::span(&plan, 1), conflict ? &conflict->hook_conflict : nullptr);
    });
}

std::uint32_t NativePlugins::claim_category_labels(void* image, std::span<const RONModBaseCategoryLabelV1> labels,
    RONModBaseCategoryLabelConflictV1* conflict) {
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    const auto result = state_->xml_paths.claim_category_labels((*current)->id, labels, conflict, [this, image, conflict] {
        auto plan = XmlPathDispatch::category_label_plan();
        return try_queue_shared_group(image, std::span(&plan, 1), conflict ? &conflict->hook_conflict : nullptr);
    });
    if (result == RONMODBASE_HOOK_GROUP_OK && !state_->population_summary_label &&
        std::ranges::any_of(labels, [](const auto& label) { return label.table == RONMODBASE_CATEGORY_LABEL_POPULATION; })) {
        try {
            auto summary = XmlPathDispatch::population_summary_label_plan();
            state_->population_summary_label = try_queue_shared_group(image, std::span(&summary, 1)) == RONMODBASE_HOOK_GROUP_OK;
        } catch (const std::exception& error) {
            runtime_event(error.what());
        }
    }
    return result;
}

std::uint32_t NativePlugins::subscribe_assimilation_upgrade(void* image,
    RONModBaseCheckAssimilationUpgradeV1Fn callback, RONModBaseHookConflictV1* conflict) {
    if (!callback) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    auto& plugin = **current;
    if (plugin.assimilation_upgrade_policy) return RONMODBASE_HOOK_GROUP_REFUSED;
    auto& dispatch = state_->assimilation_upgrade;
    dispatch.subscribe(callback);
    if (!state_->assimilation_upgrade_image) {
        try {
            std::array plans{AssimilationUpgradeDispatch::plan(reinterpret_cast<std::uintptr_t>(image))};
            const auto outcome = try_queue_shared_group(image, plans, conflict);
            if (outcome != RONMODBASE_HOOK_GROUP_OK) {
                dispatch.remove_last();
                return outcome;
            }
        } catch (...) {
            dispatch.remove_last();
            throw;
        }
        state_->assimilation_upgrade_image = image;
    }
    plugin.assimilation_upgrade_policy = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::subscribe_city_capture_refusal(RONModBaseOnCityCaptureRefusedV1Fn callback) {
    if (!callback) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if ((*current)->city_capture_refusal_subscribed) return RONMODBASE_HOOK_GROUP_REFUSED;
    state_->city_capture.subscribe_refusal(callback);
    (*current)->city_capture_refusal_subscribed = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::subscribe_city_capture(void* image, const RONModBaseCityCaptureSubscriberV1& subscription) {
    if (subscription.size != sizeof(subscription) || (!subscription.check && !subscription.captured))
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if ((*current)->city_capture_subscribed) return RONMODBASE_HOOK_GROUP_REFUSED;
    std::vector<HookRequest> plans;
    if (subscription.check && !state_->city_capture_veto_queued)
        plans = CityCaptureDispatch::veto_plans(reinterpret_cast<std::uintptr_t>(image));
    if (!state_->city_capture_queued) plans.push_back(state_->city_capture.plan());
    if (!plans.empty()) {
        const auto result = try_queue_shared_group(image, plans);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        state_->city_capture_queued = true;
        state_->city_capture_veto_queued |= subscription.check != nullptr;
    }
    if (!state_->city_capture.subscribe((*current)->id, subscription)) return RONMODBASE_HOOK_GROUP_REFUSED;
    (*current)->city_capture_subscribed = true;
    (*current)->city_capture_policy = subscription.check != nullptr;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::subscribe_building_completed(void* image, RONModBaseOnBuildingCompletedV1Fn completed) {
    if (!completed) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if ((*current)->observes_building_completed) return RONMODBASE_HOOK_GROUP_REFUSED;
    if (!state_->building_completed_queued) {
        auto plans = state_->buildings.completion_plans(reinterpret_cast<std::uintptr_t>(image));
        const auto result = try_queue_shared_group(image, plans);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        state_->building_completed_queued = true;
    }
    state_->buildings.subscribe_completed(completed);
    (*current)->observes_building_completed = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::subscribe_placement_check(void* image, std::uint32_t source,
    RONModBaseOnPlacementCheckV1Fn callback, RONModBaseHookConflictV1* conflict) {
    if (!callback || (source != RONMODBASE_PLACEMENT_TILE && source != RONMODBASE_PLACEMENT_TERRITORY))
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    const auto mask = 1u << (source - 1);
    auto& plugin = **current;
    if (plugin.placement_sources & mask) return RONMODBASE_HOOK_GROUP_REFUSED;
    if (conflict) *conflict = {};

    state_->placement_checks.subscribe(source, callback);
    if (!(state_->placement_sources & mask)) {
        std::uint32_t result{};
        try {
            auto plans = PlacementChecks::plans(reinterpret_cast<std::uintptr_t>(image), source);
            result = try_queue_shared_group(image, plans, conflict);
        } catch (...) {
            state_->placement_checks.remove_last(source);
            throw;
        }
        if (result != RONMODBASE_HOOK_GROUP_OK) {
            state_->placement_checks.remove_last(source);
            return result;
        }
        state_->placement_sources |= mask;
    }
    plugin.placement_sources |= mask;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::subscribe_unit_training(void* image, RONModBaseOnUnitTrainingV1Fn callback,
    RONModBaseHookConflictV1* conflict) {
    if (!callback) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    auto& plugin = **current;
    if (plugin.unit_training_subscribed) return RONMODBASE_HOOK_GROUP_REFUSED;
    if (conflict) *conflict = {};

    state_->buildings.subscribe_training(callback);
    if (!state_->unit_training_queued) {
        std::uint32_t result{};
        try {
            auto plans = state_->buildings.training_plans();
            result = try_queue_shared_group(image, plans, conflict);
        } catch (...) {
            state_->buildings.remove_last_training();
            throw;
        }
        if (result != RONMODBASE_HOOK_GROUP_OK) {
            state_->buildings.remove_last_training();
            return result;
        }
        state_->unit_training_queued = true;
    }
    plugin.unit_training_subscribed = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::subscribe_construction_diagnostic(void* image,
    RONModBaseOnConstructionDiagnosticV1Fn callback, RONModBaseHookConflictV1* conflict) {
    if (!callback) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    auto& plugin = **current;
    if (plugin.construction_diagnostic_subscribed) return RONMODBASE_HOOK_GROUP_REFUSED;
    if (conflict) *conflict = {};

    state_->buildings.subscribe_diagnostic(callback);
    if (!state_->construction_check_queued) {
        std::uint32_t result{};
        try {
            auto plan = BuildingDispatch::check_plan(reinterpret_cast<std::uintptr_t>(image));
            result = try_queue_shared_group(image, std::span(&plan, 1), conflict);
        } catch (...) {
            state_->buildings.remove_last_diagnostic();
            throw;
        }
        if (result != RONMODBASE_HOOK_GROUP_OK) {
            state_->buildings.remove_last_diagnostic();
            return result;
        }
        state_->construction_check_queued = true;
    }
    plugin.construction_diagnostic_subscribed = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::subscribe_construction_check(void* image, const RONModBaseConstructionSubscriberV1& subscription) {
    if (subscription.size != sizeof(subscription) || (!subscription.choose && !subscription.checked))
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if ((*current)->construction_subscribed) return RONMODBASE_HOOK_GROUP_REFUSED;
    if (!state_->construction_check_queued) {
        auto plan = BuildingDispatch::check_plan(reinterpret_cast<std::uintptr_t>(image));
        const auto result = try_queue_shared_group(image, std::span(&plan, 1));
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        state_->construction_check_queued = true;
    }
    state_->buildings.subscribe_check((*current)->id, subscription);
    (*current)->construction_subscribed = true;
    (*current)->construction_policy = subscription.choose != nullptr;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::subscribe_construction_work(void* image, const RONModBaseConstructionWorkSubscriberV1& subscription) {
    return subscribe_simulation_rules(image, {sizeof(RONModBaseSimulationRulesV1), nullptr, &subscription, nullptr, nullptr}, nullptr);
}

std::uint32_t NativePlugins::subscribe_economy(void* image, const RONModBaseEconomySubscriberV1& subscription) {
    return subscribe_simulation_rules(image, {sizeof(RONModBaseSimulationRulesV1), nullptr, nullptr, &subscription, nullptr}, nullptr);
}

std::uint32_t NativePlugins::request_solo_checksum_shortcut(void* image, RONModBaseHookConflictV1* conflict) {
    if (std::ranges::none_of(state_->plugins, [](const auto& plugin) { return plugin->submitting; }))
        return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (state_->solo_checksum_queued) return RONMODBASE_HOOK_GROUP_OK;
    auto plans = solo_checksum_plans(reinterpret_cast<std::uintptr_t>(image));
    const auto result = try_queue_shared_group(image, plans, conflict);
    state_->solo_checksum_queued = result == RONMODBASE_HOOK_GROUP_OK;
    return result;
}

std::uint32_t NativePlugins::request_sent_group_cache(void* image, RONModBaseHookConflictV1* conflict) {
    if (std::ranges::none_of(state_->plugins, [](const auto& plugin) { return plugin->submitting; }))
        return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (!state_->group_append_queued) {
        auto plan = group_append::plan();
        const auto result = try_queue_shared_group(image, std::span(&plan, 1), conflict);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        state_->mark_group_append_queued(image);
    }
    group_append::restore_sent_cache_on_failure();
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::subscribe_command_packages(void* image,
    const RONModBaseCommandPackageSubscriberV1& subscription, RONModBaseHookConflictV1* conflict) {
    if (subscription.size != sizeof(subscription) || (!subscription.before && !subscription.after) ||
        subscription.companion_count > 64 || (subscription.companion_count && !subscription.companion_hooks))
        return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    auto& plugin = **current;
    if (plugin.command_packages_subscribed) return RONMODBASE_HOOK_GROUP_REFUSED;

    std::vector<HookRequest> plans;
    plans.reserve(subscription.companion_count + 1);
    std::set<void**> output_slots;
    for (const auto& target : state_->images)
        for (const auto& plan : target.plans)
            if (plan.original_out) output_slots.insert(plan.original_out);
    for (std::uint32_t i = 0; i < subscription.companion_count; ++i) {
        const auto& hook = subscription.companion_hooks[i];
        if (hook.image != image || (hook.original_out && !output_slots.insert(hook.original_out).second))
            return RONMODBASE_HOOK_GROUP_REFUSED;
        plans.push_back(copy_hook(hook, plugin.id));
    }
    if (!state_->command_package_image) plans.push_back(state_->command_packages.plan());

    state_->command_packages.subscribe(subscription);
    try {
        if (!plans.empty()) {
            const auto result = try_queue_shared_group(image, plans, conflict);
            if (result != RONMODBASE_HOOK_GROUP_OK) {
                state_->command_packages.remove_last();
                return result;
            }
        }
    } catch (...) {
        state_->command_packages.remove_last();
        throw;
    }
    state_->command_package_image = image;
    plugin.command_packages_subscribed = true;
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::subscribe_simulation_frame(void* image, RONModBaseOnSimulationFrameV1Fn callback) {
    return subscribe_simulation_rules(image, {sizeof(RONModBaseSimulationRulesV1), callback, nullptr, nullptr, nullptr}, nullptr);
}

std::uint32_t NativePlugins::subscribe_simulation_rules(void* image, const RONModBaseSimulationRulesV1& rules,
                                                       RONModBaseHookConflictV1* conflict, std::string_view state_name) {
    if (rules.size != sizeof(rules)) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto* economy = rules.economy;
    const auto* work = rules.construction;
    const auto* saved = rules.state;
    if ((!rules.frame && !economy && !work && !saved) ||
        (economy && economy->size != sizeof(*economy)) ||
        (work && (work->size != sizeof(*work) || (!work->choose && !work->observe))))
        return RONMODBASE_HOOK_GROUP_REFUSED;
    if (saved && (saved->size != sizeof(*saved) || !saved->version || !saved->length || saved->length > 65536 ||
                  !saved->write || !saved->validate || !saved->restore)) return RONMODBASE_HOOK_GROUP_REFUSED;
    const bool income = economy && (economy->choose_income || economy->observe_income);
    const bool queue_work = economy && (economy->choose_queue || economy->observe_queue);
    if (economy && !income && !queue_work) return RONMODBASE_HOOK_GROUP_REFUSED;

    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    auto& plugin = **current;
    if ((work && plugin.construction_work_subscribed) || (economy && plugin.economy_subscribed) ||
        (rules.frame && plugin.simulation_frame_subscribed) ||
        (saved && state_name.empty() && plugin.simulation_state_version)) return RONMODBASE_HOOK_GROUP_REFUSED;

    std::string state_key;
    State::Loaded::NamedState named_state{};
    if (!state_name.empty()) {
        auto& existing = plugin.named_simulation_states;
        if (!saved || work || economy || rules.frame || !valid_feature_id(state_name) ||
            plugin.id.size() + 1 + state_name.size() > 63 ||
            std::ranges::find(existing, state_name, &State::Loaded::NamedState::name) != existing.end())
            return RONMODBASE_HOOK_GROUP_REFUSED;
        state_key = plugin.id + "/" + std::string(state_name);
        named_state = {std::string(state_name), saved->version, saved->length};
        existing.reserve(existing.size() + 1);
    }

    std::vector<HookRequest> plans;
    if (income && !state_->income_queued)
        plans = EconomyDispatch::income_plans(reinterpret_cast<std::uintptr_t>(image));
    if (queue_work && !state_->queue_work_queued) plans.push_back(EconomyDispatch::queue_plan());
    if (work && !state_->construction_work_queued) plans.push_back(BuildingDispatch::work_plan());
    if (rules.frame && !state_->simulation_frame_queued) plans.push_back(SimulationDispatch::plan());
    if (saved && !state_->simulation_state_queued) {
        auto save_plans = state_->simulation_state.plans(reinterpret_cast<std::uintptr_t>(image));
        for (auto& plan : save_plans) plans.push_back(std::move(plan));
    }

    // Until the native plan is accepted these are startup-only registrations and can be removed in reverse order.
    bool registered_work = false, registered_economy = false, registered_frame = false, registered_state = false;
    const auto rollback = [&] {
        if (registered_state) state_->simulation_state.remove_last();
        if (registered_frame) state_->simulation.remove_last();
        if (registered_economy) state_->economy.remove_last();
        if (registered_work) state_->buildings.remove_last_work();
    };
    try {
        if (work) {
            state_->buildings.subscribe_work(plugin.id, *work);
            registered_work = true;
        }
        if (economy) {
            state_->economy.subscribe(plugin.id, *economy);
            registered_economy = true;
        }
        if (rules.frame) {
            state_->simulation.subscribe(rules.frame);
            registered_frame = true;
        }
        if (saved) {
            state_->simulation_state.subscribe(state_key.empty() ? std::string_view(plugin.id) : std::string_view(state_key), *saved);
            registered_state = true;
        }
        if (!plans.empty()) {
            const auto result = try_queue_shared_group(image, plans, conflict);
            if (result != RONMODBASE_HOOK_GROUP_OK) {
                rollback();
                return result;
            }
        }
    } catch (...) {
        rollback();
        throw;
    }

    state_->income_queued |= income;
    state_->queue_work_queued |= queue_work;
    if (economy) {
        plugin.economy_subscribed = true;
        plugin.income_policy = economy->choose_income != nullptr;
        plugin.queue_policy = economy->choose_queue != nullptr;
    }
    if (work) {
        state_->construction_work_queued = true;
        plugin.construction_work_subscribed = true;
        plugin.construction_work_policy = work->choose != nullptr;
    }
    if (rules.frame) {
        state_->simulation_frame_queued = true;
        plugin.simulation_frame_subscribed = true;
    }
    if (saved) {
        state_->simulation_state_queued = true;
        if (state_key.empty()) {
            plugin.simulation_state_version = saved->version;
            plugin.simulation_state_length = saved->length;
        } else {
            plugin.named_simulation_states.push_back(std::move(named_state));
        }
    }
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t NativePlugins::try_queue_shared(void* image, HookRequest hook, bool replace) {
    auto& target = state_->image_for(image);
    hook.owner = "ronmodbase";
    for (auto& plan : target.plans) {
        if (!ranges_overlap(plan.rva, plan.expected.size(), hook.rva, hook.expected.size())) continue;
        if (replace && plan.kind == HookKind::bytes && hook.kind == HookKind::bytes &&
            plan.owner == hook.owner && plan.feature_id == hook.feature_id &&
            plan.name == hook.name && plan.rva == hook.rva && plan.expected == hook.expected &&
            hook.replacement.size() == plan.replacement.size()) {
            plan.replacement = std::move(hook.replacement);
            return RONMODBASE_HOOK_GROUP_OK;
        }
        const HookRange range{"", plan.rva, static_cast<std::uint32_t>(plan.expected.size()),
                              plan.name, plan.feature_id, plan.owner, plan.kind, 0};
        return State::report_conflict(target, range, hook, 0, nullptr, RONMODBASE_HOOK_PLANNED);
    }
    if (replace) return RONMODBASE_HOOK_GROUP_REFUSED;
    target.manager->validate(std::span<const HookRequest>(&hook, 1));
    target.plans.push_back(std::move(hook));
    return RONMODBASE_HOOK_GROUP_OK;
}

void NativePlugins::prepare(Config& config, FeatureSnapshot& snapshot, Log& log, bool fixture,
                            const WorkshopPlan* workshop) {
    state_->config = &config;
    state_->preparing_features = &snapshot;
    if (!fixture) {
        const auto game = std::filesystem::path(state_->game).parent_path();
        if (mods::has_installed_native_requirements(std::array{game / L"mods"}, mods::steam_workshop_roots(game))) {
            // The metadata-only guard remains available when the combiner itself is off.
            state_->native_data_requirements_requested = true;
            if (!state_->simulation_state_queued) {
                auto plans = state_->simulation_state.plans(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
                if (try_queue_shared_group(GetModuleHandleW(nullptr),plans) != RONMODBASE_HOOK_GROUP_OK)
                    throw std::runtime_error("Data package native requirements need the shared save/load preflight; an earlier hook owner prevented it.");
                state_->simulation_state_queued = true;
            }
            state_->simulation_state.enable_native_requirements();
            state_->native_data_requirements_queued = true;
            log.write("Data package native requirements use the shared save/load preflight");
        }
    }
    std::set<std::string_view> packaged;
    if (state_->native_data_requirements_requested) packaged.insert("mod_content");
    if (!fixture) {
        const auto content = config.plugins.find("mod_content");
        if ((content == config.plugins.end() || content->second) &&
            std::filesystem::is_regular_file(std::filesystem::path(state_->builtins) / L"mod_content.dll"))
            packaged.insert("mod_content");
        for (auto feature : features)
            if (config.enabled(feature)) packaged.insert(fix_plugin(feature));
        for (const auto& [id, enabled] : config.plugins)
            if (enabled && is_fix_plugin(id)) packaged.insert(id);
    }
    const auto profile_plugins = std::filesystem::path(state_->profile).parent_path() / L"plugins";
    auto load = [&](std::string_view id, const std::filesystem::path& directory, bool builtin, std::uint32_t workshop_package = 0) {
        auto loaded = std::make_unique<State::Loaded>(*state_, std::string(id), builtin);
        auto& entry = *loaded;
        const auto path = directory / (entry.id + ".dll");
        entry.path = path.wstring();
        entry.workshop_package = workshop_package;
        log.write("Plugin loading: " + entry.id);
        entry.library = LoadLibraryExW(path.c_str(), nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!entry.library)
            throw std::runtime_error(entry.id + ": cannot load plugin (Win32 " + std::to_string(GetLastError()) + ")");
        const auto describe = reinterpret_cast<RoNFixesGetPluginV1Fn>(
            GetProcAddress(entry.library, RONFIXES_GET_PLUGIN_V1_EXPORT));
        const auto* plugin = describe ? describe() : nullptr;
        if (!plugin || plugin->size != sizeof(RoNFixesPluginV1) ||
            !plugin->id || id != plugin->id || !plugin->version || !*plugin->version ||
            plugin->network_mode > 1 || !plugin->prepare || !plugin->start)
            throw std::runtime_error(entry.id + ": missing or invalid V1 descriptor");
        try { static_cast<void>(additive_mods::parse_mod_version(plugin->version)); }
        catch (const std::runtime_error& error) { throw std::runtime_error(entry.id + ": " + error.what()); }
        entry.descriptor = plugin;
        state_->plugins.push_back(std::move(loaded));
    };
    for (auto id : packaged) load(id, state_->builtins, true);
    for (const auto& [id, enabled] : config.plugins)
        if (enabled && !is_fix_plugin(id)) load(id, profile_plugins, false);

    if (workshop) {
        if (workshop->plugin_count > workshop->plugins.size() || workshop->option_count > workshop->options.size())
            throw std::runtime_error("Invalid Workshop plan count");
        std::set<std::string_view> ids;
        for (const auto& entry : state_->plugins) ids.insert(entry->id);
        for (const auto& plugin : std::span(workshop->plugins).first(workshop->plugin_count)) {
            if (plugin.id[std::size(plugin.id) - 1] || plugin.directory[std::size(plugin.directory) - 1] ||
                !valid_feature_id(plugin.id) || !plugin.package || is_fix_plugin(plugin.id) ||
                !std::filesystem::path(plugin.directory).is_absolute() || !ids.insert(plugin.id).second)
                throw std::runtime_error("Invalid or conflicting Workshop plugin selection");
        }
        for (const auto& plugin : std::span(workshop->plugins).first(workshop->plugin_count))
            load(plugin.id, plugin.directory, false, plugin.package);
    }

    // The resolved dependency order is authoritative. Never use discovery order to break ties.
    std::ranges::sort(state_->plugins, [&](const auto& left, const auto& right) {
        if (left->packaged != right->packaged) return left->packaged;
        const auto a = std::ranges::find(config.planned_order, left->id);
        const auto b = std::ranges::find(config.planned_order, right->id);
        return a == b ? left->id < right->id : a < b;
    });

    for (auto& entry : state_->plugins) {
        auto& plugin = *entry;
        if (plugin.packaged) continue;
        const auto register_feature = [&](std::string_view id) {
            if (!valid_feature_id(id) || id == RONMODBASE_NATIVE_DATA_REQUIREMENTS_V1_FEATURE || id == replay_archive_feature || id == simulation_commands_feature || std::ranges::find(features, id) != features.end() ||
                !state_->feature_owners.try_emplace(id, &plugin).second)
                throw std::runtime_error(plugin.id + ": invalid or duplicate feature " + std::string(id));
        };
        register_feature(plugin.descriptor->id);
        if (const auto ids = plugin.descriptor->features) {
            if (!plugin.descriptor->feature_status)
                throw std::runtime_error(plugin.id + ": feature declarations require a status callback");
            for (auto next = ids; *next; ++next) register_feature(*next);
        }
    }
    // A DLL can additionally require another feature before its own prepare callback.
    // Reordering a provider must also move every package depending on that provider.
    auto dependencies = config.planned_dependencies;
    for (const auto& entry : state_->plugins) {
        const auto need = entry->descriptor->required_feature;
        if (!need) continue;
        const auto owner = state_->feature_owners.find(need);
        if (owner != state_->feature_owners.end())
            dependencies[entry->id].insert(owner->second->id);
        else if (std::ranges::find(features, std::string_view(need)) != features.end())
            dependencies[entry->id].emplace(fix_plugin(need));
        else
            throw std::runtime_error(entry->id + ": missing provider for " + need);
    }
    std::set<std::string_view> scheduled;
    for (auto current = state_->plugins.begin(); current != state_->plugins.end(); ++current) {
        const auto ready = std::find_if(current, state_->plugins.end(), [&](const auto& entry) {
            const auto prerequisites = dependencies.find(entry->id);
            return prerequisites == dependencies.end() ||
                std::ranges::all_of(prerequisites->second, [&](const auto& id) { return scheduled.contains(id); });
        });
        if (ready == state_->plugins.end())
            throw std::runtime_error((*current)->id + ": missing or cyclic plugin requirement");
        std::rotate(current, ready, std::next(ready));
        scheduled.insert((*current)->id);
    }
    if (workshop) {
        std::set<std::string_view> options;
        for (const auto& option : std::span(workshop->options).first(workshop->option_count)) {
            if (option.id[std::size(option.id) - 1] || !valid_feature_id(option.id) || !option.package ||
                option.mode > WorkshopOptionMode::launcher_enabled || !options.insert(option.id).second)
                throw std::runtime_error("Invalid or duplicate Workshop plugin option");
            const auto owner = state_->feature_owners.find(option.id);
            if (owner == state_->feature_owners.end() || owner->second->workshop_package != option.package ||
                owner->second->id == option.id)
                throw std::runtime_error("Workshop package does not own option " + std::string(option.id));
            // A resolved selection may suspend the saved preference. Do not reapply the raw value.
            if (config.planned_labels.contains(option.id)) continue;
            // Explicit launcher choices take precedence over the local profile buffer.
            if (option.mode >= WorkshopOptionMode::launcher_disabled)
                config.fixes.insert_or_assign(option.id, option.mode == WorkshopOptionMode::launcher_enabled);
            else
                config.fixes.try_emplace(option.id, option.mode == WorkshopOptionMode::package_enabled);
        }
    }
    // Prepare may inspect the configured inventory. Start can inspect the effective
    // inventory once all plugins have reported which behaviors they installed.
    for (auto& plugin : state_->plugins) state_->read_network_modes(*plugin);
    for (auto& entry : state_->plugins) {
        auto& plugin = *entry;
        if (plugin.packaged) continue;
        const auto apply = reinterpret_cast<RONModBaseApplyStartupSettingsV1Fn>(
            GetProcAddress(plugin.library, RONMODBASE_STARTUP_SETTINGS_V1_EXPORT));
        if (!apply) continue;

        auto manifest_file = mod_settings::native_manifest(state_->profile, plugin.id);
        if (plugin.workshop_package) {
            const auto staged = std::filesystem::path(plugin.path).parent_path() / (plugin.id + ".settings.xml");
            if (std::filesystem::is_regular_file(staged)) manifest_file = staged;
        }
        manifest_file = mod_settings::definition_source(manifest_file, plugin.path);
        log.write("Plugin settings source: " + plugin.id + " " + utf8(manifest_file.wstring()));
        const auto manifest = mod_settings::load_manifest(manifest_file);
        if (manifest.plugin != plugin.id || !manifest.bindings.empty())
            throw std::runtime_error(plugin.id + ": startup settings manifest has the wrong owner or data bindings");
        const auto values = mod_settings::resolve(manifest,
            mod_settings::load_preset(manifest, mod_settings::preset_directory(state_->profile, plugin.id)));
        const auto fallback_mode = plugin.descriptor->network_mode == RF_NETWORK_REQUIRED
            ? additive_mods::NetworkMode::networked : additive_mods::NetworkMode::clientside;
        std::vector<RONModBaseSettingV1> settings;
        for (const auto& option : manifest.options) {
            if (option.scope != mod_settings::Scope::startup)
                throw std::runtime_error(plugin.id + ": only startup settings are supported by this SDK entry point");
            const auto& value = values.at(option.id);
            if (const auto it = config.planned_settings.find(plugin.id + "/" + option.id);
                it != config.planned_settings.end() && it->second != value)
                throw std::runtime_error("Preset changed after confirmation: " + option.id);
            if (option.required_feature.empty()) plugin.startup_values += "    " + option.id + " = " + value + "\r\n";
            const auto kind = option.kind == mod_settings::Kind::boolean ? RMB_SETTING_BOOLEAN :
                option.kind == mod_settings::Kind::integer ? RMB_SETTING_INTEGER : RMB_SETTING_DECIMAL;
            settings.push_back({option.id.c_str(), static_cast<std::uint32_t>(kind),
                mod_settings::numeric_value(option, value)});
            const bool networked = option.network_mode.value_or(fallback_mode) == additive_mods::NetworkMode::networked;
            if (!option.required_feature.empty() && (!networked || !plugin.required_features.contains(option.required_feature)))
                throw std::runtime_error(plugin.id + ": required setting does not reference an owned shared feature");
            if (networked) plugin.network_settings.emplace(option.id, std::pair{option.required_feature, value});
        }
        if (apply(settings.data(), static_cast<std::uint32_t>(settings.size())) != 0)
            throw std::runtime_error(plugin.id + ": startup settings rejected");
        plugin.settings_manifest = manifest_file.wstring();
        plugin.has_settings = true;
        const auto describe_editor = reinterpret_cast<RONModBaseGetSettingsEditorV1Fn>(
            GetProcAddress(plugin.library, RONMODBASE_GET_SETTINGS_EDITOR_V1_EXPORT));
        if (describe_editor) {
            const auto* editor = describe_editor();
            if (editor && editor->size == sizeof(*editor) && editor->mount && editor->collect)
                plugin.settings_editor = editor;
            else
                log.write("Plugin custom settings editor unavailable: " + plugin.id);
        }
        log.write("Plugin startup settings accepted: " + plugin.id);
    }

    state_->update_network_inventory();
    if (!fixture) {
        for (const auto& entry : state_->plugins) {
            const auto describe = reinterpret_cast<RONModBaseGetRendererModuleCallbackV1Fn>(
                GetProcAddress(entry->library, RONMODBASE_GET_RENDERER_MODULE_CALLBACK_V1_EXPORT));
            if (const auto callback = describe ? describe() : nullptr)
                state_->renderer_modules.subscribe(callback);
        }
        if (state_->renderer_modules.attach()) {
            const auto image = GetModuleHandleW(nullptr);
            for (auto& hook : state_->renderer_modules.requests(reinterpret_cast<std::uintptr_t>(image)))
                queue(image, std::move(hook));
        }
    }
    std::set<std::string_view> claims;
    for (auto& entry : state_->plugins) {
        auto& plugin = *entry;
        const auto& descriptor = *plugin.descriptor;
        const auto active = [&](const char* id) {
            const auto status = snapshot.status(id);
            return status == RF_FEATURE_ACTIVE || status == RF_FEATURE_ACTIVE_VIA_BUNDLE;
        };
        if (const auto* required = descriptor.required_feature; required && !active(required))
            throw std::runtime_error(plugin.id + ": requires active RoNFixes feature " + required);
        if (const auto* claim = descriptor.exclusive_capability) {
            if (!valid_feature_id(claim) || claim == replay_archive_feature || claim == simulation_commands_feature)
                throw std::runtime_error(plugin.id + ": invalid exclusive capability");
            const auto owner = state_->feature_owners.find(claim);
            if (active(claim) || (owner != state_->feature_owners.end() && owner->second != &plugin) ||
                !claims.insert(claim).second)
                throw std::runtime_error(plugin.id + ": exclusive capability already owned: " + claim);
        }
        const auto host = state_->host(plugin);
        plugin.prepared = true;
        plugin.submitting = true;
        const auto grouped = reinterpret_cast<RONModBasePrepareHookGroupsV1Fn>(
            GetProcAddress(plugin.library, RONMODBASE_PREPARE_HOOK_GROUPS_V1_EXPORT));
        const RONModBaseHookGroupHostV1 groups{sizeof(groups), &plugin,
            State::try_submit_group, State::try_install_late_group};
        const auto grouped_v2 = reinterpret_cast<RONModBasePrepareHookGroupsV2Fn>(
            GetProcAddress(plugin.library, RONMODBASE_PREPARE_HOOK_GROUPS_V2_EXPORT));
        const RONModBaseHookGroupHostV2 groups_v2{sizeof(groups_v2), &plugin, State::try_submit_group_v2};
        const auto result = grouped_v2 ? grouped_v2(&host, &groups, &groups_v2)
            : grouped ? grouped(&host, &groups) : descriptor.prepare(&host);
        plugin.submitting = false;
        if (result || plugin.rejected)
            throw std::runtime_error(plugin.id + ": prepare refused (status " + std::to_string(result) + ")");
        if (plugin.packaged) {
            for (auto feature : features) {
                if (fix_plugin(feature) != plugin.id || !config.enabled(feature)) continue;
                const auto status = descriptor.feature_status ? descriptor.feature_status(feature.data()) : RF_FEATURE_ACTIVE;
                snapshot.set(feature, status);
            }
        } else {
            const auto status = descriptor.feature_status && !descriptor.features
                ? descriptor.feature_status(descriptor.id) : RF_FEATURE_ACTIVE;
            snapshot.set(plugin.id, status);
            if (descriptor.features)
                for (auto id = descriptor.features; *id; ++id)
                    snapshot.set(*id, descriptor.feature_status(*id));
        }
        log.write("Plugin prepared: " + plugin.id);
    }
    if (state_->native_data_requirements_queued) {
        const auto guard = std::ranges::find_if(state_->plugins,[](const auto& plugin) { return plugin->packaged && plugin->id == "mod_content"; });
        if (guard == state_->plugins.end() || !(*guard)->descriptor->feature_status ||
            (*guard)->descriptor->feature_status(RONMODBASE_NATIVE_DATA_REQUIREMENTS_V1_FEATURE) != RF_FEATURE_ACTIVE)
            throw std::runtime_error("Data package native requirements need the accepted metadata-only start guard.");
        snapshot.set(RONMODBASE_NATIVE_DATA_REQUIREMENTS_V1_FEATURE,RF_FEATURE_ACTIVE);
    }

    std::ranges::sort(state_->replay_commands, {}, [](const auto& command) {
        return static_cast<unsigned>(command.kind) * 256 + command.version;
    });
    state_->update_network_inventory(&snapshot);

#ifdef RONMODBASE_LOAD_PROBE
    if (!fixture && GetEnvironmentVariableW(L"RONMODBASE_XML_LOAD_TEST",nullptr,0)) {
        if (mod_settings::pilot_mode() != mod_settings::PilotMode::off ||
            snapshot.status("multiplayer_fingerprint") != RF_FEATURE_ACTIVE ||
            snapshot.status("mod_observation") != RF_FEATURE_ACTIVE ||
            snapshot.status("additive_mods") != RF_FEATURE_ACTIVE)
            throw std::runtime_error("Physical load probe needs fingerprint, observation, additive mods and virtual_xml off");
        auto* image = GetModuleHandleW(nullptr);
        const auto base = reinterpret_cast<std::uintptr_t>(image);
        auto plans = state_->lifetime_plans(base);
        xml_load_test::append(plans, base);
        if (try_queue_shared_group(image, plans) != RONMODBASE_HOOK_GROUP_OK)
            throw std::runtime_error("Load probe group unavailable");
        state_->enable_lifetimes();
    }
#endif

    // Validate every image and every plugin before modifying any game bytes.
    std::set<void**> slots;
    for (const auto& target : state_->images) {
        for (const auto& plan : target.plans)
            if (plan.original_out && !slots.insert(plan.original_out).second)
                throw std::runtime_error("Original trampoline receiver used twice: " + plan.owner + "/" + plan.feature_id + "/" + plan.name);
        target.manager->validate(target.plans);
    }
}

void NativePlugins::start(Log& log, bool replay_recording_ready) {
    if (has_object_capacity_profile() && !replay_recording_ready)
        throw std::runtime_error("Object capacity requires configured replay recording and playback");
    // Map dispatch refuses both fresh starts and replays without recording support.
    // Fail before attaching the hooks, even when no simulation command was claimed.
    if (has_map_size_profiles() && !replay_recording_ready && state_->config && !state_->config->planned_labels.empty())
        throw std::runtime_error("Map size profiles require mod observation and available replay recording and playback");
    state_->preparing_features = nullptr;
    state_->xml_paths.attach();
    boat_collision::attach(state_->boat_collision_rules);
    garrison_rules::rules = state_->garrison_rules;
    air_garrison_roster::image = state_->air_garrison_image;
    air_garrison_roster::fallback_type = state_->air_garrison_aircraft;
    garrison_rules::image = state_->garrison_image;
    unit_exit_placement::placement = state_->unit_exit_placement;
    territory_border::width_multiplier = state_->territory_border_width.value_or(1.0f);
    if (state_->placement_sources) state_->placement_checks.attach();
    if (state_->city_capture_queued) state_->city_capture.attach();
    if (state_->assimilation_upgrade_image)
        state_->assimilation_upgrade.attach(reinterpret_cast<std::uintptr_t>(state_->assimilation_upgrade_image));
    if (state_->building_completed_queued || state_->construction_check_queued || state_->construction_work_queued ||
        state_->unit_training_queued)
        state_->buildings.attach();
    if (state_->income_queued || state_->queue_work_queued) state_->economy.attach();
    if (state_->command_package_image) state_->command_packages.attach(reinterpret_cast<std::uintptr_t>(state_->command_package_image));
    if (state_->simulation_frame_queued) state_->simulation.attach();
    state_->native_group_order_turn.attach();
    if (state_->simulation_state_queued) state_->simulation_state.attach(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    if (state_->embark_image)
        embark_search::configure(reinterpret_cast<std::uintptr_t>(state_->embark_image),
                                 state_->embark_radius, state_->embark_retry);
    if (state_->river_search_budget) state_->river_search.attach(state_->river_search_budget);
    if (auto& quota = state_->path_search_quota; quota) {
        const auto limit = state_->quota_search_budget.multiplier;
        path_search_budget::attach(limit, limit, &*quota);
    } else {
        path_search_budget::attach(state_->block_search_budget.multiplier, state_->tile_search_budget.multiplier);
    }
    army_mustering::attach(state_->army_mustering.population_per_unit, state_->army_mustering.maximum_units);
    unit_path_slices::attach(state_->unit_path_slices.allowance_per_frame);
    caravan_search_budget::attach(state_->caravan_search_budget ? &*state_->caravan_search_budget : nullptr);
    const auto& resumes = state_->caravan_search_resumes;
    caravan_search_resume::attach(resumes.attempts_per_frame, resumes.tracked_searches, resumes.idle_frames);
    if (state_->path_tree_cache_queued) state_->path_tree_cache.attach();
    if (state_->unit_slot_notifications_image)
        unit_slot_room::attach_notifications(reinterpret_cast<std::uintptr_t>(state_->unit_slot_notifications_image));
    if (state_->world_coordinate_floor) world_coordinates::attach(state_->world_coordinate_floor);
    if (state_->map_size_image && !state_->map_size_dispatch.attach(reinterpret_cast<std::uintptr_t>(state_->map_size_image),
            state_->map_size_claims.profiles(), replay_recording_ready, state_->map_size_labels,
            state_->map_size_claims.menu_labels()))
        throw std::logic_error("Invalid map size registry");
    if (has_map_size_profiles()) {
        // Both provider preparation orders converge here, before any hook is activated.
        const auto bind = reinterpret_cast<mods::BindScenarioGuard>(
            find_export("mod_content", mods::bind_scenario_guard_export));
        if (!bind || !bind(scenario_import::check_read))
            throw std::runtime_error("Map size profiles require active scenario observation");
    }
    if (state_->terrain_transition_limit) state_->terrain_transition.attach(*state_->terrain_transition_limit);
    if (state_->world_generator_image)
        state_->world_generation.attach(reinterpret_cast<std::uintptr_t>(state_->world_generator_image),
                                        state_->world_generator, std::move(state_->forest_filters),
                                        state_->generated_ground, std::move(state_->oil_policies));
    if (state_->terrain_neighbor_blend_image)
        state_->terrain_neighbor_blend.attach(reinterpret_cast<std::uintptr_t>(state_->terrain_neighbor_blend_image));
    if (state_->tree_visual_image)
        state_->tree_visuals.attach(reinterpret_cast<std::uintptr_t>(state_->tree_visual_image));
    if (const auto image = state_->minimap_categories_image ? state_->minimap_categories_image : state_->minimap_controls_image)
        state_->minimap_categories.attach(reinterpret_cast<std::uintptr_t>(image));
    if (state_->local_colored_pings_image)
        local_colored_pings::attach(reinterpret_cast<std::uintptr_t>(state_->local_colored_pings_image));
    if (state_->local_map_render_image)
        state_->local_map_render.attach(reinterpret_cast<std::uintptr_t>(state_->local_map_render_image),
                                        state_->minimap_drag_center);
    if (state_->map_targets_image)
        state_->map_targets.attach(reinterpret_cast<std::uintptr_t>(state_->map_targets_image));
    if (state_->wide_mountain_point_image)
        state_->mountain_points.attach(reinterpret_cast<std::uintptr_t>(state_->wide_mountain_point_image));
    if (const auto image = state_->replay_reader_image) {
        try {
            auto setup_script = replay_playback::setup_script_plans(reinterpret_cast<std::uintptr_t>(image));
            RONModBaseHookConflictV1 conflict{};
            const auto result = try_queue_shared_group(image, setup_script, &conflict);
            replay_playback::enable_setup_script_restore(result == RONMODBASE_HOOK_GROUP_OK);
            if (result == RONMODBASE_HOOK_GROUP_CONFLICT)
                log.write(std::string("REPLAY setup script conflicts with ") + conflict.owner.owner);
            else if (result != RONMODBASE_HOOK_GROUP_OK)
                log.write("REPLAY setup script could not reserve its native start sites");
        } catch (const std::exception& error) {
            log.write(error.what());
        }
    }
    for (auto& target : state_->images) target.manager->prepare("startup plugins", target.plans);
    for (auto& target : state_->images) {
        target.manager->activate();
        target.plans.clear();
    }
    if (state_->automatic_bhs) state_->automatic_bhs->bind();
    if (state_->object_capacity_image) {
        const auto target = std::ranges::find(state_->images, state_->object_capacity_image, &State::Image::base);
        const auto& profile = *state_->object_capacity_claims.effective();
        if (target == state_->images.end() ||
            !state_->object_capacity_dispatch.attach(reinterpret_cast<std::uintptr_t>(target->base),
                *target->manager, "startup plugins",
                {static_cast<int>(profile.units_per_player), static_cast<int>(profile.buildings_per_player)}))
            throw std::runtime_error("Object capacity adapter could not attach to its active startup group");
    }
    for (auto& plugin : state_->plugins) {
        const auto host = state_->host(*plugin);
        const auto& descriptor = *plugin->descriptor;
        if (plugin->packaged && (plugin->id == "mod_content" || plugin->id == "multiplayer_fingerprint")) {
            if (const auto bind = reinterpret_cast<mods::BindRequiredIds>(
                    GetProcAddress(plugin->library, "RoNModBasePluginBindRequiredIdsV1")))
                bind(State::active_required_id);
        }
        const auto result = descriptor.start(&host);
        if (result) throw std::runtime_error(plugin->id + ": start refused (status " + std::to_string(result) + ")");
        log.write("Plugin active: " + plugin->id + " " + descriptor.version
            + " NetworkMode=" + std::to_string(descriptor.network_mode));
    }
    if (state_->automatic_bhs) {
        const auto bind = reinterpret_cast<multiplayer_fingerprint::BindBhsTransfer>(
            find_export("multiplayer_fingerprint", multiplayer_fingerprint::bind_bhs_transfer_export));
        if (bind && !state_->automatic_bhs->bind_lobby(bind))
            log.write("BHS multiplayer transfer could not bind to the lobby provider");
    }
    for (const auto& target : state_->images) {
        const auto path = std::filesystem::path(module_path(static_cast<HMODULE>(target.base)));
        const auto name = path.filename().wstring();
        const auto prefix = target.base == GetModuleHandleW(nullptr) ? "hooks" :
            name == L"CrossplayProxy.dll" ? "proxy_hooks" :
            name == L"CrossplayNetLib.dll" ? "net_hooks" :
            name == L"PlayFabMultiplayerWin.dll" ? "sdk_hooks" : "image_hooks";
        log.write(std::string("READY ") + prefix + "=" + std::to_string(target.manager->count()));
    }
    if (std::ranges::none_of(state_->images, [](const auto& target) {
            return target.base == GetModuleHandleW(nullptr);
        })) log.write("READY hooks=0");
    const auto content = std::ranges::find_if(state_->plugins,[](const auto& plugin) { return plugin->packaged && plugin->id == "mod_content"; });
    const bool additive = content != state_->plugins.end() && (*content)->descriptor->feature_status &&
        (*content)->descriptor->feature_status("additive_mods") == RF_FEATURE_ACTIVE;
    state_->simulation_state.bind_native_features(mods::effective_native_features(gameplay_plugins()),additive);
}

std::vector<mods::NativeGameplayPlugin> NativePlugins::gameplay_plugins() const {
    std::vector<mods::NativeGameplayPlugin> result;
    for (const auto& plugin : state_->plugins) {
        if (!plugin->networked) continue;
        const auto entry = State::gameplay_plugin(*plugin);
        result.push_back({entry.id, entry.version, entry.path, entry.configuration, plugin->active_required_id});
    }
    return result;
}

void NativePlugins::observe_renderer(void (*observer)(bool) noexcept) noexcept {
    state_->renderer_modules.observe(observer);
}

bool NativePlugins::requires_sync(std::string_view id, bool if_unowned) const noexcept {
    const auto owner = state_->feature_owners.find(id);
    if (owner != state_->feature_owners.end()) {
        const auto& plugin = *owner->second;
        return id == plugin.id ? plugin.descriptor->network_mode == RF_NETWORK_REQUIRED :
            plugin.required_features.contains(id);
    }
    if (std::ranges::find(features, id) != features.end()) {
        for (const auto& entry : state_->plugins) {
            if (!entry->packaged || entry->id != fix_plugin(id)) continue;
            return id == entry->id ? entry->descriptor->network_mode == RF_NETWORK_REQUIRED :
                entry->required_features.contains(id);
        }
    }
    return if_unowned;
}

void NativePlugins::append_profile_labels(Config& plan) const {
    // INI plugins have no package row. Include their descriptor and their declared
    // switches alongside the managed rows, even if some switches use their default.
    for (const auto& entry : state_->plugins) {
        if (entry->packaged || entry->workshop_package) continue;
        plan.planned_labels.try_emplace(entry->id, entry->id);
        plan.fixes.try_emplace(entry->id, true);
        if (const auto ids = entry->descriptor->features)
            for (auto next = ids; *next; ++next)
                plan.planned_labels.try_emplace(*next, entry->id + " / " + *next);
    }
}

std::string NativePlugins::activation_inventory(const FeatureSnapshot& actual, bool german) const {
    std::string text;
    for (const auto& target : state_->images) text += target.startup_conflicts;
    for (const auto& entry : state_->plugins) {
        text += entry->id + "  " + entry->descriptor->version;
        if (entry->networked) {
            // Hash only this plugin's effective configuration, not the live multiplayer agreement.
            const auto& value = entry->configuration;
            text += "   MP config SHA-256 " + sha256(std::span(
                reinterpret_cast<const std::uint8_t*>(value.data()), value.size()));
        }
        text += "\r\n" + entry->startup_values;
        for (const auto& [id, setting] : entry->network_settings) {
            const auto& [feature, value] = setting;
            if (feature.empty()) continue;
            const auto state=actual.status(feature);
            const bool active=state==RF_FEATURE_ACTIVE || state==RF_FEATURE_ACTIVE_VIA_BUNDLE;
            text += "    "+id+" = "+value+(active ? (german ? " [aktiv]" : " [active]") :
                (german ? " [inaktiv]" : " [inactive]"))+" / "+feature+"\r\n";
        }
    }
    return text;
}

void NativePlugins::start_context_callbacks(Log& log) {
    for (auto& plugin : state_->plugins) {
        const auto opt_in = reinterpret_cast<RONModBaseRegisterContextCallbacksV1Fn>(
            GetProcAddress(plugin->library, RONMODBASE_REGISTER_CONTEXT_CALLBACKS_V1_EXPORT));
        if (!opt_in) continue;
        const RONModBaseContextHostV1 host{sizeof(host), plugin.get(), State::subscribe_context, State::enable_context};
        std::uint32_t result = RONMODBASE_CONTEXT_INTERNAL_ERROR;
        plugin->subscribing = true;
        try { result = opt_in(&host); } catch (...) {}
        plugin->subscribing = false;
        if (result != RONMODBASE_CONTEXT_OK) {
            state_->contexts.discard(plugin->id);
            log.write("Context callbacks refused: " + plugin->id + " (status " + std::to_string(result) + ")");
        }
    }
    state_->contexts.ready();
}

void* NativePlugins::begin_context(const char* mode) noexcept {
    try { check_hooks(); }
    catch (...) {} // Observation must preserve the dispatcher even on diagnostic failure.
    return state_->contexts.begin(mode);
}

std::uint32_t NativePlugins::query_hooks(std::uintptr_t image, std::uint32_t rva, std::uint32_t length,
                                        RONModBaseNativeHookV1* entries, std::uint32_t capacity, std::uint32_t& count) {
    std::scoped_lock lock(state_->late_mutex);
    const auto target = std::ranges::find(state_->images, reinterpret_cast<void*>(image), &State::Image::base);
    if (target == state_->images.end()) {
        count = 0;
        return RONMODBASE_HOOK_NO_MATCH;
    }
    auto matches = target->manager->overlapping(rva, length);
    count = static_cast<std::uint32_t>(matches.size());
    if (!count) return RONMODBASE_HOOK_NO_MATCH;
    if (count > capacity) return RONMODBASE_HOOK_BUFFER_TOO_SMALL;
    std::ranges::sort(matches, {}, &HookRange::start);
    for (std::size_t i = 0; i < matches.size(); ++i) {
        const auto& range = matches[i];
        const auto flags = range.module == "startup plugins" ? 0u : unsigned(RONMODBASE_HOOK_LATE);
        entries[i] = hook_record(*target->manager, target->base, range, flags);
    }
    return RONMODBASE_HOOK_OK;
}

std::uint32_t NativePlugins::check_hooks() {
    std::scoped_lock lock(state_->late_mutex);
    std::uint32_t conflicts = 0;
    for (const auto& image : state_->images) conflicts += image.manager->recheck();
    return conflicts;
}

// Keep the manager, plugin libraries and callback contexts alive until process exit.
void NativePlugins::retain() noexcept {
    state_->restart_mapping = 0;
    state_->artifact_mapping = 0;
    state_->config = nullptr;
    state_->running.store(true, std::memory_order_release);
}

std::uint32_t NativePlugins::status(std::string_view feature, std::uint32_t published) const noexcept {
    const auto owner = state_->feature_owners.find(feature);
    if (owner != state_->feature_owners.end()) {
        const auto& plugin = *owner->second;
        if (plugin.descriptor->feature_status &&
            (feature != plugin.id || !plugin.descriptor->features))
            return plugin.descriptor->feature_status(owner->first.data());
        return published;
    }
    if (published != RF_FEATURE_ACTIVE) return published;
    const auto base_feature = std::ranges::find(features, feature);
    if (base_feature == features.end()) return published;
    const auto id = fix_plugin(feature);
    for (const auto& plugin : state_->plugins)
        if (plugin->packaged && plugin->id == id && plugin->descriptor->feature_status)
            return plugin->descriptor->feature_status(base_feature->data());
    return published;
}

FARPROC NativePlugins::find_export(std::string_view id, const char* name) const noexcept {
    for (const auto& plugin : state_->plugins)
        if (plugin->packaged && plugin->id == id) return GetProcAddress(plugin->library, name);
    return nullptr;
}

bool NativePlugins::settings_editor(std::uint32_t index, RONModBaseLoadedPluginSettingsV2& entry) const noexcept {
    for (const auto& plugin : state_->plugins) {
        if (!plugin->has_settings || index-- != 0) continue;
        entry = {sizeof(entry), plugin->id.c_str(), plugin->settings_editor, plugin->settings_manifest.c_str()};
        return true;
    }
    return false;
}
}
