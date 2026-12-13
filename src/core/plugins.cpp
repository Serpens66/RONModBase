#include "plugins.hpp"
#include "platform.hpp"
#include "workshop_plan.hpp"
#include "mods/mod_settings.hpp"
#include "mods/mod_settings_paths.hpp"
#include <RoNFixes/settings.h>
#include "hooks/manager.hpp"
#include "hooks/context_dispatch.hpp"
#include "fixes/additive_mods/rules.hpp"
#include <psapi.h>
#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <algorithm>
#include <cstring>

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

    static std::uint32_t __stdcall install_late(void* context, const RoNFixesHookV1* hooks,
                                               std::uint32_t count) noexcept {
        auto& plugin = *static_cast<Loaded*>(context);
        auto& state = plugin.owner;
        if (!state.running.load(std::memory_order_acquire) || !hooks || !count) return 1;
        try {
            std::vector<HookRequest> plans;
            plans.reserve(count);
            for (std::uint32_t i = 0; i < count; ++i) {
                if (hooks[i].image != hooks[0].image) throw std::runtime_error("Late group must use one image");
                plans.push_back(copy_hook(hooks[i], plugin.id));
            }
            std::scoped_lock lock(state.late_mutex);
            const auto base = hooks[0].image;
            const bool new_image = std::ranges::find(state.images, base, &Image::base) == state.images.end();
            auto& target = state.image_for(base);
            try {
                target.manager->install(plugin.id, plans);
            } catch (...) {
                if (new_image && !target.manager->count())
                    std::erase_if(state.images, [base](const auto& image) { return image.base == base; });
                throw;
            }
            return 0;
        } catch (const std::exception& e) { runtime_event(e.what()); }
        catch (...) {}
        return 1;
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
            plugin.networked = plugin.descriptor->network_mode == RF_NETWORK_REQUIRED ||
                !plugin.configuration.empty();
        }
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
        const auto result = descriptor.prepare(&host);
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
        auto& entry = entries[i];
        entry = {};
        entry.image = image;
        entry.rva = range.start;
        entry.validated_length = range.length;
        entry.displaced_length = range.displaced;
        entry.kind = range.kind == HookKind::inline_hook ? RF_HOOK_INLINE : RF_HOOK_MID;
        if (range.module != "startup plugins") entry.flags |= RONMODBASE_HOOK_LATE;
        const auto copy = [&](auto& buffer, std::string_view value) {
            if (value.size() >= sizeof(buffer)) entry.flags |= RONMODBASE_HOOK_TEXT_TRUNCATED;
            std::memcpy(buffer, value.data(), std::min(value.size(), sizeof(buffer) - 1));
        };
        copy(entry.module, target->manager->binary_name());
        copy(entry.owner, range.owner);
        copy(entry.feature, range.feature_id);
        copy(entry.site, range.site);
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
