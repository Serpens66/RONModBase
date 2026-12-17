#include "core/platform.hpp"
#include "core/plugins.hpp"
#include "core/workshop_plan.hpp"
#include "game/ee2024/build.hpp"
#include "game/ee2024/map_target_input.hpp"
#include <algorithm>
#include <cstring>
#include <iostream>
#include <memory>

#pragma comment(linker, "/EXPORT:HookGroupFixtureShared=_HookGroupFixtureShared@0")
#pragma comment(linker, "/EXPORT:HookGroupFixtureA=_HookGroupFixtureA@0")
#pragma comment(linker, "/EXPORT:HookGroupFixtureB=_HookGroupFixtureB@0")
#pragma comment(linker, "/EXPORT:HookGroupFixtureRaw=_HookGroupFixtureRaw@0")
#pragma comment(linker, "/EXPORT:HookGroupFixtureV2=_HookGroupFixtureV2@0")

extern "C" __declspec(naked) DWORD WINAPI HookGroupFixtureShared() { __asm { mov eax, 7 } __asm { ret } }
extern "C" __declspec(naked) DWORD WINAPI HookGroupFixtureA() { __asm { mov eax, 10 } __asm { ret } }
extern "C" __declspec(naked) DWORD WINAPI HookGroupFixtureB() { __asm { mov eax, 11 } __asm { ret } }
extern "C" __declspec(naked) DWORD WINAPI HookGroupFixtureRaw() { __asm { mov eax, 20 } __asm { ret } }

extern "C" __declspec(naked) DWORD WINAPI HookGroupFixtureV2() { __asm { mov eax, 42 } __asm { nop } __asm { ret } }

namespace {
using Call = DWORD (WINAPI*)();

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

Call resolve(HMODULE image, const char* name) {
    const auto entry = reinterpret_cast<Call>(GetProcAddress(image, name));
    require(entry != nullptr, name);
    return entry;
}

void exercise(const std::filesystem::path& directory, rf::Log& log, bool reverse_discovery,
              bool prefer_second) {
    rf::Config config;
    if (prefer_second) {
        config.planned_order = {"fixture_group_a", "fixture_group_b"};
        config.planned_dependencies["fixture_group_a"].insert("fixture_group_b");
    }
    config.fixes["missing_ini_feature"] = true;
    rf::FeatureSnapshot snapshot(config);
    rf::WorkshopPlan plan{};
    plan.plugin_count = 2;
    const auto path = directory.wstring();
    for (std::size_t i = 0; i != plan.plugin_count; ++i) {
        auto& plugin = plan.plugins[i];
        require(path.size() < std::size(plugin.directory), "Fixture path too long");
        std::ranges::copy(path, plugin.directory);
        const bool second = (i != 0) != reverse_discovery;
        std::ranges::copy(std::string_view(second ? "fixture_group_b" : "fixture_group_a"), plugin.id);
        plugin.package = static_cast<std::uint32_t>(i + 1);
    }
    const auto image = GetModuleHandleW(nullptr);
    const auto shared = resolve(image, "HookGroupFixtureShared");
    const auto first = resolve(image, "HookGroupFixtureA");
    const auto second = resolve(image, "HookGroupFixtureB");
    const auto raw = resolve(image, "HookGroupFixtureRaw");
    const auto shared_v2 = resolve(image, "HookGroupFixtureV2");
    {
        rf::NativePlugins plugins(rf::module_path(), directory / "hook-group.ini", directory,
                                  directory / "hook-group.log", 0, 0);
        plugins.prepare(config, snapshot, log, true, &plan);
        require(shared() == 7 && first() == 10 && second() == 11 && raw() == 20 && shared_v2() == 42, "Prepare touched fixture code");
        require(snapshot.status("missing_ini_feature") == RF_FEATURE_UNAVAILABLE &&
            plugins.requires_sync("missing_ini_feature", true) && !plugins.requires_sync("missing_ini_feature", false),
            "An absent direct INI provider has no proven local classification");
        const auto actual = rf::mods::effective_native_features(plugins.gameplay_plugins());
        std::vector<std::string> expected_features{"fixture_group_a", "fixture_group_b",
            prefer_second ? "fixture_group_b_shared" : "fixture_group_a_shared"};
        std::ranges::sort(expected_features);
        require(actual == expected_features, "Native prerequisites must include both required IDs and only the admitted shared feature");
        require(snapshot.status("fixture_group_a_shared") == static_cast<std::uint32_t>(
                    prefer_second ? RF_FEATURE_UNAVAILABLE : RF_FEATURE_ACTIVE),
            "First plugin reported wrong effective status");
        require(snapshot.status("fixture_group_b_shared") == static_cast<std::uint32_t>(
                    prefer_second ? RF_FEATURE_ACTIVE : RF_FEATURE_UNAVAILABLE),
            "Second plugin reported wrong effective status");
        plugins.start(log);
        require(shared_v2() == 43, "Equivalent byte patch with overlapping guards was not installed");
        const auto image_base = reinterpret_cast<std::uintptr_t>(image);
        const auto v2_rva = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(shared_v2) - image_base);
        RONModBaseNativeHookV1 records[4]{};
        std::uint32_t record_count{};
        require(plugins.query_hooks(image_base, v2_rva, 7, records, 4, record_count) == 0 && record_count == 3,
                "Expected one writer and two independent compatible guards");
        require(std::ranges::count(records, std::uint32_t{RONMODBASE_HOOK_BYTES}, &RONModBaseNativeHookV1::kind) == 1 &&
                std::ranges::count(records, std::uint32_t{RONMODBASE_HOOK_GUARD}, &RONModBaseNativeHookV1::kind) == 2,
                "Incorrect native ownership records for V2 plans");
        require(shared() == (prefer_second ? 207u : 107u), "Wrong plugin took the disputed site");
        require(raw() == (prefer_second ? 220u : 120u), "Raw patch went to the wrong plugin");
        require(first() == 110 && second() == 211, "One of the compatible sites was dropped");
        const auto first_dll = GetModuleHandleW(L"fixture_group_a.dll");
        const auto second_dll = GetModuleHandleW(L"fixture_group_b.dll");
        require(resolve(first_dll, "HookGroupFixtureRoster")() == (prefer_second ? 2u : 0u) &&
            resolve(second_dll, "HookGroupFixtureRoster")() == (prefer_second ? 1u : 0u),
            "Required plugin inventory reported the wrong order");
        const auto gameplay = plugins.gameplay_plugins();
        const std::string_view primary = prefer_second ? "fixture_group_b" : "fixture_group_a";
        const std::string_view secondary = prefer_second ? "fixture_group_a" : "fixture_group_b";
        require(gameplay.size() == 2 && gameplay[0].id == primary && gameplay[1].id == secondary &&
            gameplay[0].configuration == std::string(primary) + "_shared\nengine:simulation_sdk=3\n" +
                (prefer_second ? "load-order:1\n" : "") &&
            gameplay[1].configuration == std::string("engine:simulation_sdk=3\n") +
                (prefer_second ? "load-order:2\n" : ""),
            "Host's copied gameplay inventory differs from the compatibility callback");
        snapshot.set(primary, RF_FEATURE_UNAVAILABLE);
        snapshot.set(secondary, RF_FEATURE_ACTIVE_VIA_BUNDLE);
        plugins.refresh_network_inventory(snapshot);
        const auto revised = rf::mods::effective_native_features(plugins.gameplay_plugins());
        require(std::ranges::find(revised, primary) == revised.end() &&
                std::ranges::find(revised, secondary) != revised.end(),
                "Only accepted plugin IDs can satisfy native prerequisites after a status refresh");
        snapshot.set(primary, RF_FEATURE_ACTIVE);
        snapshot.set(secondary, RF_FEATURE_ACTIVE);
        plugins.refresh_network_inventory(snapshot);
        const auto refreshed = plugins.gameplay_plugins();
        require(refreshed.size() == gameplay.size() &&
                refreshed[0].configuration == gameplay[0].configuration &&
                refreshed[1].configuration == gameplay[1].configuration,
                "Refreshing effective inventory must retain exactly one simulation SDK revision marker");
        const auto profile = directory / "hook-group.ini";
        const auto install = rf::mods::inspect_gameplay_inventory(directory, profile, {}, gameplay);
        require(install.installed.size() == 64 &&
                install.installed != rf::mods::inspect_gameplay_inventory(directory, profile, {}, {}).installed,
                "Host's effective plugin roster did not reach the installation digest");
        plugins.retain();
        require(resolve(prefer_second ? first_dll : second_dll, "HookGroupFixtureCheckLate")() == 0,
            "The late group did not report the installed owner");
    }
    require(shared() == 7 && first() == 10 && second() == 11 && raw() == 20 && shared_v2() == 42, "Host teardown failed to restore code");
}

struct MapRegistration {
    rf::NativePlugins& plugins;
    HMODULE image;
    bool native;
    std::uint32_t status{RONMODBASE_HOOK_GROUP_UNAVAILABLE};
};

const char* __stdcall projected_target(void*, const RONModBaseMapTargetInputV1*) { return nullptr; }
const char* __stdcall native_target(void*, const RONModBaseMapTargetInputV2*) { return nullptr; }
std::uint32_t __stdcall arm_map(void*, const RONModBaseMapTargetInputV1*) { return 0; }

void __stdcall prepare_map(void* context) {
    auto& test = *static_cast<MapRegistration*>(context);
    if (test.native) {
        constexpr RONModBaseMapTargetListenerV2 listener{sizeof(listener), nullptr, arm_map, native_target};
        test.status = test.plugins.register_map_target_input_v2(test.image, &listener, nullptr);
    } else {
        constexpr RONModBaseMapTargetListenerV1 listener{sizeof(listener), nullptr, projected_target};
        test.status = test.plugins.register_map_target_input(test.image, &listener, nullptr);
    }
}

void exercise_map_target_inventory(const std::filesystem::path& directory, const std::filesystem::path& executable,
                                   rf::Log& log) {
    require(rf::is_ee2024(rf::inspect_binary(executable)), "Unexpected game module for map-target inventory fixture");
    const auto release = [](void* handle) { FreeLibrary(static_cast<HMODULE>(handle)); };
    const std::unique_ptr<void, decltype(release)> image(
        LoadLibraryExW(executable.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES), release);
    require(static_cast<bool>(image), "Could not load a nonexecuting game image for map-target claims");
    const auto base = reinterpret_cast<std::uintptr_t>(image.get());
    // Both map target versions validate the relocated GetKeyState operand.
    auto* const operand = reinterpret_cast<void*>(base + 0x4c7263);
    const auto relocated = base + 0x6c53e8;
    DWORD protection{}, ignored{};
    require(VirtualProtect(operand, sizeof(relocated), PAGE_EXECUTE_WRITECOPY, &protection) != FALSE,
        "Could not relocate the map-target fixture operand");
    std::memcpy(operand, &relocated, sizeof(relocated));
    require(VirtualProtect(operand, sizeof(relocated), protection, &ignored) != FALSE,
        "Could not restore the map-target fixture operand protection");

    using Configure = void (__stdcall *)(void (__stdcall *)(void*), void*);
    const std::unique_ptr<void, decltype(release)> first(LoadLibraryW((directory / L"fixture_group_a.dll").c_str()), release);
    const std::unique_ptr<void, decltype(release)> second(LoadLibraryW((directory / L"fixture_group_b.dll").c_str()), release);
    require(first && second, "Could not keep both map-target fixture descriptors loaded");
    const auto configure_a = reinterpret_cast<Configure>(GetProcAddress(static_cast<HMODULE>(first.get()),
        "HookGroupFixtureConfigureMap"));
    const auto configure_b = reinterpret_cast<Configure>(GetProcAddress(static_cast<HMODULE>(second.get()),
        "HookGroupFixtureConfigureMap"));
    require(configure_a && configure_b, "Could not access the map-target fixture prepare callbacks");

    rf::WorkshopPlan plan{};
    plan.plugin_count = 2;
    const auto path = directory.wstring();
    for (std::size_t i = 0; i != plan.plugin_count; ++i) {
        auto& plugin = plan.plugins[i];
        require(path.size() < std::size(plugin.directory), "Fixture path too long");
        std::ranges::copy(path, plugin.directory);
        std::ranges::copy(std::string_view(i ? "fixture_group_b" : "fixture_group_a"), plugin.id);
        plugin.package = static_cast<std::uint32_t>(i + 1);
    }
    const auto check = [&](bool native, bool blocked) {
        auto config = rf::parse_config("");
        rf::FeatureSnapshot snapshot(config);
        rf::NativePlugins plugins(rf::module_path(), directory / "hook-group.ini", directory,
                                  directory / "hook-group.log", 0, 0);
        if (blocked) {
            auto guard = rf::map_target_input::Dispatch::native_target_guard();
            guard.owner = "fixture_blocked_map";
            plugins.queue(image.get(), std::move(guard));
        }
        MapRegistration a{plugins, static_cast<HMODULE>(image.get()), native};
        MapRegistration b{plugins, static_cast<HMODULE>(image.get()), native};
        configure_a(prepare_map, &a);
        configure_b(prepare_map, &b);
        plugins.prepare(config, snapshot, log, true, &plan);
        configure_a(nullptr, nullptr);
        configure_b(nullptr, nullptr);
        const auto expected = blocked ? RONMODBASE_HOOK_GROUP_CONFLICT : RONMODBASE_HOOK_GROUP_OK;
        require(a.status == expected && b.status == expected,
                "The local map fixtures did not receive the expected registration result");
        const auto gameplay = plugins.gameplay_plugins();
        if (native && !blocked) {
            require(gameplay.size() == 2 && gameplay[0].id == "fixture_group_a" && gameplay[1].id == "fixture_group_b" &&
                std::ranges::all_of(gameplay, [](const auto& entry) {
                    return entry.configuration == "engine:object_lifetimes=v1/optional\nengine:simulation_sdk=3\n";
                }), "Initial and shared V2 claims must both carry the lifetime capability");
        } else {
            require(gameplay.empty(), "V1 and conflicting V2 requests must remain local");
        }
    };
    check(false, false);
    check(true, true);
    check(true, false);
}
}

int wmain(int argc, wchar_t** argv) {
    try {
        require(argc == 2 || argc == 3, "Expected fixture directory and optional game image");
        const auto directory = std::filesystem::absolute(argv[1]);
        rf::Log log(directory / "hook-group.log");
        // Metadata dependencies can specify B before A. Discovery order alone cannot.
        for (const bool reverse : {false, true}) {
            exercise(directory, log, reverse, false);
            exercise(directory, log, reverse, true);
        }
        if (argc == 3) exercise_map_target_inventory(directory, std::filesystem::absolute(argv[2]), log);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
