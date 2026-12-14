#include "plugins.hpp"
#include "mods/tooltip_values.hpp"
#include "platform.hpp"
#include "workshop_plan.hpp"
#include "mods/mod_settings.hpp"
#include "mods/mod_settings_paths.hpp"
#include <RoNFixes/hook_groups.h>
#include <RoNFixes/settings.h>
#include "hooks/manager.hpp"
#include "hooks/context_dispatch.hpp"
#include "hooks/renderer_module.hpp"
#include "game/ee2024/territory_budget.hpp"
#include "game/ee2024/territory_border.hpp"
#include "game/ee2024/border_cache.hpp"
#include "game/ee2024/border_cleanup.hpp"
#include "game/ee2024/border_geometry.hpp"
#include "game/ee2024/border_morph.hpp"
#include "game/ee2024/border_morph_producers.hpp"
#include "game/ee2024/random_ranges.hpp"
#include "game/ee2024/path_search_budget.hpp"
#include "game/ee2024/path_tree_cache.hpp"
#include "game/ee2024/minimap_mountains.hpp"
#include "game/ee2024/minimap_drag.hpp"
#include "game/ee2024/minimap_projection.hpp"
#include "game/ee2024/minimap_zoom.hpp"
#include "game/ee2024/mountain_placement.hpp"
#include "game/ee2024/mountain_point_indices.hpp"
#include "game/ee2024/terrain_picking.hpp"
#include "game/ee2024/terrain_surface.hpp"
#include "game/ee2024/world_coordinates.hpp"
#include <RoNFixes/world_coordinates.h>
#include "game/ee2024/terrain_transition_budget.hpp"
#include "hooks/xml_path.hpp"
#include "hooks/city_capture.hpp"
#include "hooks/buildings.hpp"
#include "hooks/economy.hpp"
#include "hooks/simulation.hpp"
#include "hooks/simulation_state.hpp"
#include "hooks/river_search.hpp"
#include "fixes/additive_mods/rules.hpp"
#include <psapi.h>
#include <atomic>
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

std::vector<GroupEntry> copy_group(const RONModBaseHookGroupV1* group, std::string_view owner) {
    if (!group || group->size != sizeof(*group) ||
        (!group->hook_count && !group->patch_count) ||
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
        std::string settings_configuration;
        std::set<std::string_view, std::less<>> required_features;
        bool networked{};
        std::uint32_t workshop_package{};
        bool world_coordinate_capacity{};
        std::uint32_t territory_budget{};
        std::uint32_t river_search_budget{};
        bool path_tree_cache{};
        std::uint32_t block_search_budget{};
        std::uint32_t tile_search_budget{};
        std::uint32_t integer_random_mapping{};
        bool fast_mountain_placement{};
        bool city_capture_subscribed{};
        bool city_capture_policy{};
        bool observes_building_completed{};
        bool construction_subscribed{};
        bool construction_policy{};
        bool construction_work_subscribed{};
        bool construction_work_policy{};
        bool economy_subscribed{};
        bool income_policy{};
        bool queue_policy{};
        bool simulation_frame_subscribed{};
        std::uint32_t simulation_state_version{};
        std::uint32_t simulation_state_length{};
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
    };
    std::wstring game, profile, builtins, log_path;
    std::uintptr_t restart_mapping{}, artifact_mapping{};
    const Config* config{};
    std::vector<std::unique_ptr<Loaded>> plugins;
    std::map<std::string_view, Loaded*, std::less<>> feature_owners;
    std::vector<Image> images;
    std::mutex late_mutex;
    ContextDispatch contexts;
    RendererModuleDispatch renderer_modules;
    XmlPathDispatch xml_paths;
    TooltipValues tooltip_values;
    bool xml_path_queued{};
    bool xml_exact_queued{};
    CityCaptureDispatch city_capture;
    bool city_capture_queued{};
    bool city_capture_veto_queued{};
    BuildingDispatch buildings;
    bool building_completed_queued{};
    bool construction_check_queued{};
    bool construction_work_queued{};
    EconomyDispatch economy;
    bool income_queued{};
    bool queue_work_queued{};
    SimulationDispatch simulation;
    bool simulation_frame_queued{};
    SimulationStateDispatch simulation_state;
    bool simulation_state_queued{};
    std::uint32_t world_coordinate_floor{};
    std::uint32_t territory_budget{};
    RiverSearch river_search;
    std::uint32_t river_search_budget{};
    std::string_view river_search_owner;
    struct SearchBudgetClaim { std::uint32_t multiplier{}; std::string_view owner; };
    PathTreeCache path_tree_cache;
    bool path_tree_cache_queued{};
    SearchBudgetClaim block_search_budget;
    SearchBudgetClaim tile_search_budget;
    std::uint32_t integer_random_mapping{};
    std::optional<std::uint8_t> territory_border_opacity;
    std::string_view territory_border_owner;
    bool wide_border_cleanup{};
    bool wide_border_geometry{};
    bool wide_border_morph{};
    bool wide_border_cache{};
    bool terrain_picking{};
    bool rectangular_terrain_surface{};
    bool flat_minimap_mountains{};
    bool minimap_drag_center{};
    bool minimap_zoom_projection{};
    std::uint32_t minimap_zoom_limit{};
    std::string minimap_zoom_owner;
    bool fast_mountain_placement{};
    TerrainTransitionBudget terrain_transition;
    MountainPointIndices mountain_points;
    void* wide_mountain_point_image{};
    std::optional<std::uint32_t> terrain_transition_limit;
    std::string_view terrain_transition_owner;
    std::atomic<bool> running{};

    ~State() {
        // Trampolines and their output slots are owned by still-loaded plugins.
        while (!images.empty()) images.pop_back();
        for (auto it = plugins.rbegin(); it != plugins.rend(); ++it)
            if ((*it)->prepared && (*it)->descriptor->abort) (*it)->descriptor->abort();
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
            runtime_event(std::format("Hook group refused: {} / {} / {} overlaps {} / {} / {} in {} at RVA 0x{:X}",
                request.owner, request.feature_id, request.name, range.owner, range.feature_id, range.site,
                image.manager->binary_name(), std::max(request.rva, range.start)));
        } catch (...) {}
        return RONMODBASE_HOOK_GROUP_CONFLICT;
    }

    static std::uint32_t __stdcall try_submit_group(void* context, const RONModBaseHookGroupV1* group,
        RONModBaseHookConflictV1* conflict) noexcept {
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
            auto entries = copy_group(group, plugin.id);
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
                for (const auto& plan : image.plans) {
                    if (!ranges_overlap(request.rva, request.expected.size(), plan.rva, plan.expected.size()))
                        continue;
                    const HookRange range{"", plan.rva, static_cast<std::uint32_t>(plan.expected.size()),
                        plan.name, plan.feature_id, plan.owner, plan.kind, 0};
                    return report_conflict(image, range, request, i, conflict, RONMODBASE_HOOK_PLANNED);
                }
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
        const auto* config = static_cast<Loaded*>(context)->owner.config;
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
        } else if (const auto ids = plugin.descriptor->features) {
            for (auto next = ids; *next; ++next) register_mode(*next);
        }
    }

    void update_network_inventory(const FeatureSnapshot* installed = nullptr) {
        for (auto& entry : plugins) {
            auto& plugin = *entry;
            plugin.configuration.clear();
            for (const auto id : plugin.required_features) {
                if (installed) {
                    const auto status = installed->status(id);
                    if (status != RF_FEATURE_ACTIVE && status != RF_FEATURE_ACTIVE_VIA_BUNDLE) continue;
                } else if (!config->enabled(id)) {
                    continue;
                }
                plugin.configuration.append(id);
                plugin.configuration.push_back('\n');
            }
            plugin.configuration.append(plugin.settings_configuration);
            plugin.configuration.append(xml_paths.fingerprint(plugin.id));
            if (plugin.city_capture_policy) plugin.configuration.append("engine:city_capture_policy\n");
            if (plugin.construction_policy) plugin.configuration.append("engine:construction_check_policy\n");
            if (plugin.construction_work_policy) plugin.configuration.append("engine:construction_work_policy\n");
            if (plugin.income_policy) plugin.configuration.append("engine:leader_income_policy\n");
            if (plugin.queue_policy) plugin.configuration.append("engine:queue_work_policy\n");
            if (plugin.simulation_state_version) {
                plugin.configuration.append("engine:simulation_state=" + std::to_string(plugin.simulation_state_version) +
                    "," + std::to_string(plugin.simulation_state_length) + "\n");
            }
            if (plugin.world_coordinate_capacity)
                plugin.configuration.append("engine:world_coordinate_floor=" +
                    std::to_string(world_coordinate_floor) + "\n");
            if (plugin.territory_budget)
                plugin.configuration.append("engine:territory_update_budget=" +
                    std::to_string(plugin.territory_budget) + "\n");
            if (plugin.river_search_budget)
                plugin.configuration.append("engine:river_search_budget=" +
                    std::to_string(plugin.river_search_budget) + "\n");
            if (plugin.path_tree_cache) plugin.configuration.append("engine:path_tree_cache_v1\n");
            if (plugin.block_search_budget)
                plugin.configuration.append("engine:block_search_budget=" + std::to_string(plugin.block_search_budget) + "\n");
            if (plugin.tile_search_budget)
                plugin.configuration.append("engine:tile_search_budget=" + std::to_string(plugin.tile_search_budget) + "\n");
            if (plugin.integer_random_mapping)
                plugin.configuration.append("engine:integer_random_mapping=" +
                    std::to_string(plugin.integer_random_mapping) + "\n");
            if (plugin.fast_mountain_placement) plugin.configuration.append("engine:fast_mountain_placement\n");
            plugin.networked = plugin.descriptor->network_mode == RF_NETWORK_REQUIRED ||
                !plugin.configuration.empty();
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

    static std::uint32_t __stdcall networked_plugin(void* context, std::uint32_t index,
                                                    RoNFixesNetworkedPluginV1* entry) noexcept {
        if (!entry) return 0;
        for (const auto& plugin : static_cast<Loaded*>(context)->owner.plugins) {
            if (!plugin->networked) continue;
            if (index-- != 0) continue;
            *entry = {plugin->descriptor->id, plugin->descriptor->version, plugin->path.c_str(), plugin->configuration.c_str()};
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
        *claim = {};
        claim->block_multiplier = block_claim.multiplier;
        claim->tile_multiplier = tile_claim.multiplier;
        if (block_claim.multiplier) block_claim.owner.copy(claim->block_owner, sizeof(claim->block_owner) - 1);
        if (tile_claim.multiplier) tile_claim.owner.copy(claim->tile_owner, sizeof(claim->tile_owner) - 1);
    };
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

std::uint32_t NativePlugins::request_integer_random_mapping(void* image, std::uint32_t mapping,
                                                            RONModBaseHookConflictV1* conflict) {
    if (mapping != RONMODBASE_INTEGER_RANDOM_MIXED_MULTIPLY_HIGH) return RONMODBASE_HOOK_GROUP_REFUSED;
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;

    if (!state_->integer_random_mapping) {
        auto plans = random_ranges::mixed_multiply_high_plans();
        const auto result = try_queue_shared_group(image, plans, conflict);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        state_->integer_random_mapping = mapping;
    }
    (*current)->integer_random_mapping = mapping;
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
    auto plans = minimap_drag::plans(reinterpret_cast<std::uintptr_t>(image));
    const auto result = try_queue_shared_group(image, plans, conflict);
    state_->minimap_drag_center = result == RONMODBASE_HOOK_GROUP_OK;
    return result;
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
        for (auto& plan : zoom_plans) plans.push_back(std::move(plan));
        if (!state_->minimap_zoom_projection) {
            for (auto& plan : minimap_projection::plans(base)) plans.push_back(std::move(plan));
        }
        const auto result = try_queue_shared_group(image, plans, claim ? &claim->hook_conflict : nullptr);
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
        state_->minimap_zoom_projection = true;
        state_->minimap_zoom_limit = maximum_zoom;
        state_->minimap_zoom_owner = std::move(owner);
    }
    if (claim) {
        claim->maximum_zoom = state_->minimap_zoom_limit;
        state_->minimap_zoom_owner.copy(claim->owner, sizeof(claim->owner) - 1);
    }
    return state_->minimap_zoom_limit == maximum_zoom ? RONMODBASE_HOOK_GROUP_OK : RONMODBASE_HOOK_GROUP_CONFLICT;
}

std::uint32_t NativePlugins::request_minimap_zoom_projection(void* image, RONModBaseHookConflictV1* conflict) {
    if (!preparing_plugin()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    if (state_->minimap_zoom_projection) return RONMODBASE_HOOK_GROUP_OK;
    auto plans = minimap_projection::plans(reinterpret_cast<std::uintptr_t>(image));
    const auto result = try_queue_shared_group(image, plans, conflict);
    state_->minimap_zoom_projection = result == RONMODBASE_HOOK_GROUP_OK;
    return result;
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

std::uint32_t NativePlugins::try_queue_shared_group(void* image, std::span<HookRequest> hooks,
                                                   RONModBaseHookConflictV1* conflict) {
    auto& target = state_->image_for(image);
    for (std::size_t index = 0; index < hooks.size(); ++index) {
        const auto& hook = hooks[index];
        for (const auto& plan : target.plans) {
            if (!ranges_overlap(plan.rva, plan.expected.size(), hook.rva, hook.expected.size())) continue;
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

std::uint32_t NativePlugins::try_queue_xml_path(void* image, bool exact) {
    std::vector<HookRequest> plans;
    if (!state_->xml_path_queued) plans.push_back(XmlPathDispatch::plan());
    if (exact && !state_->xml_exact_queued) plans.push_back(XmlPathDispatch::exact_plan());
    if (plans.empty()) return RONMODBASE_HOOK_GROUP_OK;
    const auto result = try_queue_shared_group(image, plans);
    if (result != RONMODBASE_HOOK_GROUP_OK) return result;
    state_->xml_path_queued = true;
    state_->xml_exact_queued |= exact;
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
                                           RONModBaseXmlPathConflictV1* conflict) {
    const auto current = std::ranges::find_if(state_->plugins, [](const auto& plugin) { return plugin->submitting; });
    if (current == state_->plugins.end()) return RONMODBASE_HOOK_GROUP_UNAVAILABLE;
    return state_->xml_paths.claim((*current)->id, paths, conflict, [this, image] {
        return try_queue_xml_path(image, true);
    });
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

std::uint32_t NativePlugins::subscribe_simulation_frame(void* image, RONModBaseOnSimulationFrameV1Fn callback) {
    return subscribe_simulation_rules(image, {sizeof(RONModBaseSimulationRulesV1), callback, nullptr, nullptr, nullptr}, nullptr);
}

std::uint32_t NativePlugins::subscribe_simulation_rules(void* image, const RONModBaseSimulationRulesV1& rules,
                                                       RONModBaseHookConflictV1* conflict) {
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
        (rules.frame && plugin.simulation_frame_subscribed) || (saved && plugin.simulation_state_version))
        return RONMODBASE_HOOK_GROUP_REFUSED;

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
            state_->simulation_state.subscribe(plugin.id, *saved);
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
        plugin.simulation_state_version = saved->version;
        plugin.simulation_state_length = saved->length;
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
    std::set<std::string_view> packaged;
    if (!fixture) {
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

    std::ranges::stable_sort(state_->plugins, [&](const auto& left, const auto& right) {
        return config.priority(left->id) > config.priority(right->id);
    });

    for (auto& entry : state_->plugins) {
        auto& plugin = *entry;
        if (plugin.packaged) continue;
        const auto register_feature = [&](std::string_view id) {
            if (!valid_feature_id(id) || std::ranges::find(features, id) != features.end() ||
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
    if (workshop) {
        std::set<std::string_view> options;
        for (const auto& option : std::span(workshop->options).first(workshop->option_count)) {
            if (option.id[std::size(option.id) - 1] || !valid_feature_id(option.id) || !option.package ||
                option.enabled > 1 || !options.insert(option.id).second)
                throw std::runtime_error("Invalid or duplicate Workshop plugin option");
            const auto owner = state_->feature_owners.find(option.id);
            if (owner == state_->feature_owners.end() || owner->second->workshop_package != option.package ||
                owner->second->id == option.id)
                throw std::runtime_error("Workshop package does not own option " + std::string(option.id));
            // An explicit choice in the player's local profile overrides a packaged default.
            config.fixes.try_emplace(option.id, option.enabled != 0);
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

        const auto manifest_file = mod_settings::native_manifest(state_->profile, plugin.id);
        const auto manifest = mod_settings::load_manifest(manifest_file);
        if (manifest.plugin != plugin.id || !manifest.bindings.empty())
            throw std::runtime_error(plugin.id + ": startup settings manifest has the wrong owner or data bindings");
        const auto values = mod_settings::resolve(manifest,
            mod_settings::load_preset(manifest, mod_settings::preset_directory(state_->profile, plugin.id)));
        const auto fallback_mode = plugin.descriptor->network_mode == RF_NETWORK_REQUIRED
            ? additive_mods::NetworkMode::networked : additive_mods::NetworkMode::clientside;
        mod_settings::Values network_values;
        std::vector<RONModBaseSettingV1> settings;
        for (const auto& option : manifest.options) {
            if (option.scope != mod_settings::Scope::startup)
                throw std::runtime_error(plugin.id + ": only startup settings are supported by this SDK entry point");
            const auto& value = values.at(option.id);
            const auto kind = option.kind == mod_settings::Kind::boolean ? RMB_SETTING_BOOLEAN :
                option.kind == mod_settings::Kind::integer ? RMB_SETTING_INTEGER : RMB_SETTING_DECIMAL;
            settings.push_back({option.id.c_str(), static_cast<std::uint32_t>(kind),
                mod_settings::numeric_value(option, value)});
            if (option.network_mode.value_or(fallback_mode) == additive_mods::NetworkMode::networked)
                network_values.emplace(option.id, value);
        }
        for (const auto& [id, value] : network_values)
            plugin.settings_configuration.append("setting:" + id + "=" + value + "\n");
        if (apply(settings.data(), static_cast<std::uint32_t>(settings.size())) != 0)
            throw std::runtime_error(plugin.id + ": startup settings rejected");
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
            if (!valid_feature_id(claim)) throw std::runtime_error(plugin.id + ": invalid exclusive capability");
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
        const auto result = grouped ? grouped(&host, &groups) : descriptor.prepare(&host);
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

    state_->update_network_inventory(&snapshot);

    // Validate every image and every plugin before modifying any game bytes.
    std::set<void**> slots;
    for (const auto& target : state_->images) {
        for (const auto& plan : target.plans)
            if (plan.original_out && !slots.insert(plan.original_out).second)
                throw std::runtime_error("Original trampoline receiver used twice: " + plan.owner + "/" + plan.feature_id + "/" + plan.name);
        target.manager->validate(target.plans);
    }
}

void NativePlugins::start(Log& log) {
    state_->xml_paths.attach();
    if (state_->city_capture_queued) state_->city_capture.attach();
    if (state_->building_completed_queued || state_->construction_check_queued || state_->construction_work_queued)
        state_->buildings.attach();
    if (state_->income_queued || state_->queue_work_queued) state_->economy.attach();
    if (state_->simulation_frame_queued) state_->simulation.attach();
    if (state_->simulation_state_queued) state_->simulation_state.attach();
    if (state_->river_search_budget) state_->river_search.attach(state_->river_search_budget);
    path_search_budget::attach(state_->block_search_budget.multiplier, state_->tile_search_budget.multiplier);
    if (state_->path_tree_cache_queued) state_->path_tree_cache.attach();
    if (state_->world_coordinate_floor) world_coordinates::attach(state_->world_coordinate_floor);
    if (state_->terrain_transition_limit) state_->terrain_transition.attach(*state_->terrain_transition_limit);
    if (state_->wide_mountain_point_image)
        state_->mountain_points.attach(reinterpret_cast<std::uintptr_t>(state_->wide_mountain_point_image));
    for (auto& target : state_->images) target.manager->prepare("startup plugins", target.plans);
    for (auto& target : state_->images) {
        target.manager->activate();
        target.plans.clear();
    }
    for (auto& plugin : state_->plugins) {
        const auto host = state_->host(*plugin);
        const auto& descriptor = *plugin->descriptor;
        const auto result = descriptor.start(&host);
        if (result) throw std::runtime_error(plugin->id + ": start refused (status " + std::to_string(result) + ")");
        log.write("Plugin active: " + plugin->id + " " + descriptor.version
            + " NetworkMode=" + std::to_string(descriptor.network_mode));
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

bool NativePlugins::settings_editor(std::uint32_t index, RONModBaseLoadedPluginSettingsV1& entry) const noexcept {
    for (const auto& plugin : state_->plugins) {
        if (!plugin->has_settings || index-- != 0) continue;
        entry = {sizeof(entry), plugin->id.c_str(), plugin->settings_editor};
        return true;
    }
    return false;
}
}
