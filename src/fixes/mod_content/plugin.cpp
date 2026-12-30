#include "fixes/plugin_support.hpp"
#include "mods/virtual_rules.hpp"
#include "fixes/mod_observation/context.hpp"
#include "fixes/mod_observation/artifact.hpp"
#include "fixes/mod_observation/module.hpp"
#include "mods/artifact_sidecar.hpp"
#include "mods/runtime_observation.hpp"
#include "mods/gameplay_inventory.hpp"
#include <RoNFixes/feature_status.h>
#include <RoNFixes/xml_paths.h>

#pragma comment(linker, "/EXPORT:RoNModBasePluginBindRequiredIdsV1=_RoNModBasePluginBindRequiredIdsV1@4")
extern "C" void __stdcall RoNModBasePluginBindRequiredIdsV1(rf::mods::ActiveRequiredId query) noexcept {
    rf::mods::active_required_id = query;
}

#pragma comment(linker, "/EXPORT:RoNFixesGetPluginV1=_RoNFixesGetPluginV1@0")
#pragma comment(linker, "/EXPORT:RoNFixesGetPluginNetworkModeV1=_RoNFixesGetPluginNetworkModeV1@4")
#pragma comment(linker, "/EXPORT:RoNFixesPluginReadModEventV1=_RoNFixesPluginReadModEventV1@16")
#pragma comment(linker, "/EXPORT:RoNModBasePluginBindContextDispatchV1=_RoNModBasePluginBindContextDispatchV1@8")

#pragma comment(linker, "/EXPORT:RoNModBasePluginBindReplayArtifactV1=_RoNModBasePluginBindReplayArtifactV1@8")

#pragma comment(linker, "/EXPORT:RoNModBasePluginBindGameplayInputV1=_RoNModBasePluginBindGameplayInputV1@4")
#pragma comment(linker, "/EXPORT:RoNModBasePluginBindGameplayInputV2=_RoNModBasePluginBindGameplayInputV2@4")

#pragma comment(linker, "/EXPORT:RoNModBasePluginBindScenarioGuardV1=_RoNModBasePluginBindScenarioGuardV1@4")

namespace rf::additive_mods {
void initialize_pilot(const std::filesystem::path&, const std::filesystem::path&);
const wchar_t* final_rules(const wchar_t*) noexcept;
ModuleCheck check(const BuildIdentity& identity);
std::vector<HookRequest> hooks(bool with_rules, const std::filesystem::path& settings_profile, bool shared_xml_path, bool metadata_guard);
void bind_native_feature_query(RoNFixesQueryFeatureV1Fn query) noexcept;
void bind_native_features(std::vector<std::string> features, bool available);
const wchar_t* __stdcall rules_path(const RONModBaseXmlPathEventV1* event) noexcept;
}

#pragma comment(linker, "/EXPORT:RoNModBaseSoloRulesV1=_RoNModBaseSoloRulesV1@4")
extern "C" const wchar_t* __stdcall RoNModBaseSoloRulesV1(const wchar_t* resolved) noexcept {
    return rf::additive_mods::final_rules(resolved);
}

namespace {
constexpr char plugin_id[] = "mod_content";
bool observation{};
bool replay_observation{};
bool additive_rules{};
bool additive_conflict{};
bool settings{};
bool native_requirements{};

std::uint32_t __stdcall prepare(const RoNFixesPluginHostV1* host) noexcept {
    return rf::plugin_support::prepare(host, [](const auto& api) {
        if (!api.feature_enabled) return static_cast<std::uint32_t>(rf::Status::invalid_request);
        if (api.feature_enabled(api.context, "mod_observation")) {
            const auto result = rf::plugin_support::prepare_fix(api, "mod_observation",
                rf::mod_observation::check, rf::mod_observation::hooks);
            if (result != rf::plugin_support::success) return result;
            observation = true;
        } else if (api.feature_enabled(api.context, rf::mods::replay_observation_feature)) {
            const auto result = rf::plugin_support::prepare_fix(api, rf::mods::replay_observation_feature,
                rf::mod_observation::check, rf::mod_observation::replay_hooks);
            if (result != rf::plugin_support::success) return result;
            replay_observation = true;
        }
        auto rules_enabled = api.feature_enabled(api.context, "additive_mods") != 0;
        const auto settings_enabled = api.feature_enabled(api.context, "mod_settings") != 0;
        const bool requirements_enabled = api.feature_enabled(api.context,RONMODBASE_NATIVE_DATA_REQUIREMENTS_V1_FEATURE) != 0;
        bool shared_xml_path = false;
        if (rules_enabled || requirements_enabled) {
            HMODULE host_module{};
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(api.submit_hook), &host_module);
            rf::additive_mods::bind_native_feature_query(host_module ? reinterpret_cast<RoNFixesQueryFeatureV1Fn>(
                GetProcAddress(host_module,RONFIXES_QUERY_FEATURE_V1_EXPORT)) : nullptr);
            const auto subscribe = host_module ? reinterpret_cast<RONModBaseSubscribeXmlPathV1Fn>(
                GetProcAddress(host_module, RONMODBASE_SUBSCRIBE_XML_PATH_V1_EXPORT)) : nullptr;
            if (rules_enabled && subscribe) {
                const auto result = subscribe(rf::additive_mods::rules_path);
                shared_xml_path = result == RONMODBASE_HOOK_GROUP_OK;
                additive_conflict = result == RONMODBASE_HOOK_GROUP_CONFLICT;
                if (!shared_xml_path && !additive_conflict) return static_cast<std::uint32_t>(rf::Status::hook_error);
                rules_enabled = shared_xml_path;
            }
        }
        if (rules_enabled || settings_enabled || requirements_enabled) {
            const auto check = rf::additive_mods::check(rf::inspect_binary(api.game_exe));
            if (check.status != rf::Status::ok) return static_cast<std::uint32_t>(check.status);
            const auto plan = rf::additive_mods::hooks(rules_enabled,
                settings_enabled ? std::filesystem::path(api.profile) : std::filesystem::path{}, shared_xml_path, requirements_enabled);
            const auto result = rf::plugin_support::submit(api, GetModuleHandleW(nullptr),
                requirements_enabled ? RONMODBASE_NATIVE_DATA_REQUIREMENTS_V1_FEATURE : rules_enabled ? "additive_mods" : "mod_settings", plan);
            if (result != rf::plugin_support::success) return result;
            additive_rules = rules_enabled;
            native_requirements = requirements_enabled;
            settings = settings_enabled;
        }
        return rf::plugin_support::success;
    });
}

std::uint32_t __stdcall start(const RoNFixesPluginHostV1* host) noexcept {
    try {
        std::vector<rf::mods::NativeGameplayPlugin> declarations;
        if (host && host->networked_plugin) {
            RoNFixesNetworkedPluginV1 entry{};
            for (std::uint32_t index = 0; host->networked_plugin(host->context,index,&entry); ++index)
                declarations.push_back({entry.id,entry.version,entry.path,entry.configuration ? entry.configuration : "",
                                        rf::mods::active_required_id && rf::mods::active_required_id(host->context, entry.id)});
        }
        rf::additive_mods::bind_native_features(rf::mods::effective_native_features(declarations),host && host->networked_plugin);
        if (rf::mod_settings::pilot_mode() != rf::mod_settings::PilotMode::off) {
            if (!additive_rules || !observation || !settings)
                throw std::runtime_error("Virtual XML requires additive_mods, mod_settings and mod_observation");
            rf::additive_mods::initialize_pilot(std::filesystem::path(host->game_exe).parent_path(),host->profile);
        }
        if (!observation) return rf::plugin_support::success;
        rf::mods::initialize_mod_observation(std::filesystem::path(host->game_exe).parent_path());
        if (host->artifact_mapping) {
            try {
                if (!rf::mods::bind_artifact_outbox(rf::plugin_support::duplicate_mapping(host->artifact_mapping)))
                    rf::runtime_event("MODARTIFACT outbox unavailable");
            } catch (const std::exception&) {
                rf::runtime_event("MODARTIFACT outbox unavailable");
            }
        }
        return rf::plugin_support::success;
    } catch (const std::exception& error) {
        rf::runtime_event(error.what());
        return static_cast<std::uint32_t>(rf::Status::internal_error);
    } catch (...) {
        return static_cast<std::uint32_t>(rf::Status::internal_error);
    }
}

std::uint32_t __stdcall status(const char* id) noexcept {
    const std::string_view name(id);
    if (name == RONMODBASE_NATIVE_DATA_REQUIREMENTS_V1_FEATURE) return native_requirements ? RF_FEATURE_ACTIVE : RF_FEATURE_OFF;
    if (name == "mod_observation") return observation ? RF_FEATURE_ACTIVE : RF_FEATURE_OFF;
    if (name == rf::mods::replay_observation_feature) return observation || replay_observation ? RF_FEATURE_ACTIVE : RF_FEATURE_OFF;
    if (name == "mod_settings") return settings ? RF_FEATURE_ACTIVE : RF_FEATURE_OFF;
    if (name == "additive_mods")
        return additive_rules ? RF_FEATURE_ACTIVE : additive_conflict ? RF_FEATURE_UNAVAILABLE : RF_FEATURE_OFF;
    return RF_FEATURE_UNKNOWN;
}

void __stdcall abort_preparation() noexcept {
    rf::mod_observation::bind_replay_artifact(nullptr, nullptr);
    rf::mod_observation::bind_scenario_guard(nullptr);
    rf::mod_observation::bind_gameplay_input(nullptr);
    rf::mod_observation::bind_gameplay_input_v2(nullptr);
    rf::mods::unbind_artifact_outbox();
    rf::mods::abort_mod_observation();
    observation = false;
    replay_observation = false;
    additive_rules = false;
    additive_conflict = false;
    settings = false;
    native_requirements = false;
}

constexpr RoNFixesPluginV1 plugin{
    sizeof(RoNFixesPluginV1), plugin_id, "1.0.0", RF_NETWORK_LOCAL, nullptr, nullptr,
    prepare, start, status, abort_preparation
};
}

extern "C" const RoNFixesPluginV1* __stdcall RoNFixesGetPluginV1(void) { return &plugin; }

extern "C" void __stdcall RoNModBasePluginBindContextDispatchV1(rf::ContextBegin begin, rf::ContextEnd end) noexcept {
    rf::mod_observation::bind_context_dispatch(begin, end);
}

extern "C" void __stdcall RoNModBasePluginBindReplayArtifactV1(rf::mods::WantsReplayArtifact wants,
                                                               rf::mods::ReplayArtifactFinished finished) noexcept {
    if (observation || replay_observation) rf::mod_observation::bind_replay_artifact(wants, finished);
}

extern "C" bool __stdcall RoNModBasePluginBindScenarioGuardV1(rf::mods::ScenarioGuard guard) noexcept {
    if (!observation) return false;
    rf::mod_observation::bind_scenario_guard(guard);
    return true;
}

extern "C" void __stdcall RoNModBasePluginBindGameplayInputV1(rf::mods::ObserveGameplayInput observe) noexcept {
    if (observation || replay_observation) rf::mod_observation::bind_gameplay_input(observe);
}

extern "C" void __stdcall RoNModBasePluginBindGameplayInputV2(rf::mods::ObserveGameplayInputV2 observe) noexcept {
    if (observation || replay_observation) rf::mod_observation::bind_gameplay_input_v2(observe);
}

extern "C" std::uint32_t __stdcall RoNFixesGetPluginNetworkModeV1(const char* id) {
    // Additive rules also change how partial packages are classified and
    // suppressed outside Solo. The Workshop editor and observation are local.
    return (std::string_view(id) == "additive_mods" || std::string_view(id) == RONMODBASE_NATIVE_DATA_REQUIREMENTS_V1_FEATURE) ? RF_NETWORK_REQUIRED : RF_NETWORK_LOCAL;
}

extern "C" std::uint32_t __stdcall RoNFixesPluginReadModEventV1(std::uint64_t after, RoNFixesModEventV1* event,
                                                            std::uint32_t size) noexcept {
    if (!observation) return RF_MOD_EVENT_UNAVAILABLE;
    return rf::mods::read_mod_event(after, event, size);
}
