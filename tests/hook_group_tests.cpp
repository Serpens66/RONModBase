#include "core/platform.hpp"
#include "core/plugins.hpp"
#include "core/workshop_plan.hpp"
#include <algorithm>
#include <iostream>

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
              std::string_view settings, bool prefer_second) {
    auto config = rf::parse_config(settings);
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
            gameplay[0].configuration == std::string(primary) + "_shared\n" + (prefer_second ? "load-order:1\n" : "") &&
            gameplay[1].configuration == (prefer_second ? "load-order:2\n" : ""),
            "Host's copied gameplay inventory differs from the compatibility callback");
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
}

int wmain(int argc, wchar_t** argv) {
    try {
        require(argc == 2, "Expected fixture directory");
        const auto directory = std::filesystem::absolute(argv[1]);
        rf::Log log(directory / "hook-group.log");
        exercise(directory, log, false, "", false);
        exercise(directory, log, false, "[plugin_priority]\nfixture_group_b=20\n", true);
        exercise(directory, log, true, "", true);
        exercise(directory, log, true, "[plugin_priority]\nfixture_group_a=20\n", false);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
