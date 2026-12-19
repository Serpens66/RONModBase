#include "mods/runtime_observation.hpp"
#include "fixes/mod_observation/module.hpp"
#include "game/ee2024/scenario_import.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string_view>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Input {
    RoNFixesModFileSource source{};
    std::uint32_t count{};
    bool had_buffer{};
    std::array<std::uint8_t, 4> bytes{};
};
std::array<Input, 4> consumed{};
std::size_t next_input{};

void store_input(Input& input, RoNFixesModFileSource source, const std::uint8_t* bytes,
                 std::uint32_t count) noexcept {
    input.source = source;
    input.count = count;
    input.had_buffer = bytes != nullptr;
    if (bytes && count == input.bytes.size()) std::memcpy(input.bytes.data(), bytes, count);
}

void __stdcall observe_input(RoNFixesModFileSource source, const std::uint8_t* bytes, std::uint32_t count) noexcept {
    if (next_input == consumed.size()) return;
    store_input(consumed[next_input++], source, bytes, count);
}

struct PathInput {
    Input input;
    std::array<wchar_t, 64> path{};
    std::uint32_t length{};
    bool had_path{};
};
std::array<PathInput, 4> consumed_with_path{};
std::size_t next_path_input{};

void __stdcall observe_input_v2(RoNFixesModFileSource source, const wchar_t* path, std::uint32_t path_length,
                                const std::uint8_t* bytes, std::uint32_t count) noexcept {
    if (next_path_input == consumed_with_path.size()) return;
    auto& item = consumed_with_path[next_path_input++];
    store_input(item.input, source, bytes, count);
    item.had_path = path != nullptr;
    item.length = path_length;
    if (path && path_length <= item.path.size()) std::copy_n(path, path_length, item.path.begin());
}

struct NativeName {
    const void* backing;
    std::uint16_t constant_length;
    std::uint16_t offset;
    std::uint16_t length;
    std::uint8_t flags;
};

void verify_gameplay_read_hooks() {
    const rf::BuildIdentity identity{rf::ee2024_hash, rf::ee2024_guid, 1, IMAGE_FILE_MACHINE_I386};
    const auto plans = rf::mod_observation::hooks(identity);
    const auto callback = [&](std::string_view name) {
        const auto hook = std::ranges::find(plans, name, &rf::HookRequest::name);
        require(hook != plans.end() && hook->kind == rf::HookKind::mid_hook, "Missing shared gameplay input site");
        return reinterpret_cast<void(*)(safetyhook::Context&)>(hook->destination);
    };
    const auto read_bhs = callback("mod_bhs_read");
    const auto read_scenario = callback("mod_scenario_read");
    rf::mod_observation::bind_gameplay_input(observe_input);
    rf::mod_observation::bind_gameplay_input_v2(observe_input_v2);
    const std::array<std::uint8_t, 4> disk{0xff, 0xfe, 0x61, 0};
    constexpr std::wstring_view bhs_path = LR"(X:\Data\library.bhs)";
    constexpr wchar_t bhs_backing[] = LR"(>X:\Data\library.bhs<)";
    const NativeName bhs_name{bhs_backing, static_cast<std::uint16_t>(std::size(bhs_backing) - 1), 1,
                              static_cast<std::uint16_t>(bhs_path.size()), 1};
    safetyhook::Context script{};
    script.edi = reinterpret_cast<std::uintptr_t>(disk.data());
    script.esi = reinterpret_cast<std::uintptr_t>(&bhs_name);
    script.eax = script.ebx = static_cast<std::uint32_t>(disk.size());
    read_bhs(script);
    script.eax = 3;
    read_bhs(script);
    script.eax = script.ebx = 0;
    read_bhs(script);

    const std::array<std::uint8_t, 4> scenario{0x5c, 0x9a, 0x34, 0x01};
    alignas(4) std::array<std::uint8_t, 0x158> frame{};
    constexpr std::wstring_view scenario_path = LR"(X:\Scenarios\match.scx)";
    const wchar_t* scenario_backing = LR"(>X:\Scenarios\match.scx<)";
    const NativeName scenario_name{&scenario_backing, 0, 1, static_cast<std::uint16_t>(scenario_path.size()), 0};
    std::memcpy(frame.data() + frame.size() - 0x150, &scenario_name, sizeof(scenario_name));
    constexpr std::int32_t request = static_cast<std::int32_t>(scenario.size());
    std::memcpy(frame.data() + frame.size() - 0x68, &request, sizeof(request));
    safetyhook::Context chunk{};
    chunk.ebp = reinterpret_cast<std::uintptr_t>(frame.data() + frame.size());
    chunk.esi = reinterpret_cast<std::uintptr_t>(scenario.data());
    chunk.eax = request;
    read_scenario(chunk);
    chunk.eax = 2;
    read_scenario(chunk);
    const auto length = [&] {
        std::int32_t value{};
        std::memcpy(&value, frame.data() + frame.size() - 0x68, sizeof value);
        return value;
    };
    require(length() == request, "Observation alone must leave the native length unchanged");
    require(next_input == 4 && consumed[0].source == RF_MOD_BHS_READ && consumed[0].bytes == disk &&
            !consumed[1].had_buffer && consumed[1].count == 0 &&
            consumed[2].source == RF_MOD_SCENARIO_READ && consumed[2].bytes == scenario &&
            !consumed[3].had_buffer && consumed[3].count == 0,
            "The shared observer lost the consumed bytes or accepted a partial read");
    const auto has_path = [](const PathInput& item, std::wstring_view expected) {
        return item.had_path && item.length == expected.size() &&
            std::wstring_view(item.path.data(), item.length) == expected;
    };
    const auto failed_without_path = [](const PathInput& item) {
        return !item.had_path && item.length == 0 && !item.input.had_buffer && item.input.count == 0;
    };
    require(next_path_input == 4 && has_path(consumed_with_path[0], bhs_path) &&
            consumed_with_path[0].input.source == RF_MOD_BHS_READ && consumed_with_path[0].input.bytes == disk &&
            failed_without_path(consumed_with_path[1]) && has_path(consumed_with_path[2], scenario_path) &&
            consumed_with_path[2].input.source == RF_MOD_SCENARIO_READ && consumed_with_path[2].input.bytes == scenario &&
            failed_without_path(consumed_with_path[3]),
            "The path-aware observer lost a native filename or reported a path for a partial read");

    const auto guards = rf::scenario_import::plans(0);
    for (const auto& guard : guards) for (const auto& hook : plans)
        require(!rf::ranges_overlap(guard.rva, guard.expected.size(), hook.rva, hook.expected.size()),
                "Map-size claims must coexist with their observation prerequisite");
    next_input = 0;
    rf::mod_observation::bind_scenario_guard(rf::scenario_import::check_read);
    chunk.eax = request;
    read_scenario(chunk);
    require(length() == 0 && next_input == 1 && consumed[0].bytes == scenario,
            "The observer must see the complete read even if the terrain guard rejects its contents");
    std::memcpy(frame.data() + frame.size() - 0x68, &request, sizeof request);
    chunk.eax = 2;
    read_scenario(chunk);
    require(length() == 0 && next_input == 2 && !consumed[1].had_buffer && !consumed[1].count,
            "Partial input must reach neither the terrain parser nor the native reader");
    rf::mod_observation::bind_scenario_guard(nullptr);
    rf::mod_observation::bind_gameplay_input(nullptr);
    next_path_input = 0;
    std::memcpy(frame.data() + frame.size() - 0x68, &request, sizeof request);
    read_scenario(chunk);
    require(length() == request && next_input == 2 && next_path_input == 1 &&
            failed_without_path(consumed_with_path[0]),
            "Removing V1 or the map-size guard must leave the V2 observer active");
    rf::mod_observation::bind_gameplay_input_v2(nullptr);
    read_scenario(chunk);
    require(next_path_input == 1, "Removing V2 must stop delivery to that observer");
}
}

int main() try {
    verify_gameplay_read_hooks();
    using namespace rf::mods;
    constexpr auto base = LR"(D:\Steam\steamapps\common\Rise of Nations)";
    constexpr auto local_file = LR"(d:\steam\STEAMAPPS\common\Rise of Nations\MODS\Test Pack\Data\rules.xml)";
    constexpr auto workshop_file = LR"(F:\Alt\steamapps\workshop\content\287450\1234\scenario\Scripts\test.bhs)";
    auto source = identify_observed_mod(base, local_file);
    require(source && source->origin == RF_MOD_ORIGIN_LOCAL && source->package == "Test Pack"
        && source->file == "Data/rules.xml", "Wrong local package or path");
    source = identify_observed_mod(base, workshop_file);
    require(source && source->origin == RF_MOD_ORIGIN_WORKSHOP && source->package == "1234"
        && source->file == "scenario/Scripts/test.bhs", "Wrong Workshop item or path");
    require(!identify_observed_mod(base, LR"(D:\Steam\steamapps\common\Rise of Nations\mods\..\data\rules.xml)"),
        "Vanilla file reported as a mod");
    require(!identify_observed_mod(base, LR"(F:\Alt\steamapps\workshop\content\287451\1234\test.bhs)"),
        "Another Steam app reported as RoN");
    require(!identify_observed_mod(base, LR"(mods\pack\Data\rules.xml)"), "Relative path had no engine base");

    ModObservation recorder(base, 4);
    const auto solo = recorder.enter("quick-battle");
    const auto one = recorder.file(local_file, RF_MOD_XML_PARSED);
    require(one && one->context_instance == solo.context_instance && one->source == RF_MOD_XML_PARSED,
        "File event did not retain context/source");
    require(!recorder.file(local_file, RF_MOD_XML_PARSED), "Duplicate observation within the same context");
    const auto replay = recorder.enter("replay");
    const auto read = recorder.file(workshop_file, RF_MOD_BHS_READ);
    require(read && read->context_instance == replay.context_instance, "Nested context was ignored");
    const auto exit = recorder.leave();
    require(exit && exit->kind == RF_MOD_CONTEXT_LEFT && exit->context_instance == replay.context_instance,
        "Wrong context left");
    const auto artifact = recorder.artifact(RF_MOD_SAVE_WRITER_FINISHED,
        LR"(D:\Steam\steamapps\common\Rise of Nations\savegame\Tests\match.svx)");
    require(artifact.context_instance == solo.context_instance &&
        std::string_view(artifact.file) == "savegame/Tests/match.svx", "Artifact either leaked absolute path or lost parent");
    require(recorder.leave()->context_instance == solo.context_instance && !recorder.leave(), "Unbalanced observer");
    RoNFixesModEventV1 event{};
    require(recorder.read(0, event) == RF_MOD_EVENT_GAP && event.sequence == 4, "Missing retention gap");
    require(recorder.read(event.sequence, event) == RF_MOD_EVENT_OK && event.sequence == 5,
        "Consumer cursor could not resume after gap");
    require(recorder.read(7, event) == RF_MOD_EVENT_EMPTY && event.sequence == 5, "Empty read modified the output");
    ModObservation generated_recorder(base);
    constexpr auto generated = LR"(D:\Temp\RoNFixes-Rules-1\rules.xml)";
    constexpr auto fragment = LR"(D:\Steam\steamapps\common\Rise of Nations\mods\Test Pack\Data\rules.patch.xml)";
    require(generated_recorder.bind_generated_rules(generated, fragment), "Failed to bind generated rules");
    require(!generated_recorder.bind_generated_rules(generated, workshop_file), "Duplicate snapshot was rebound");
    require(generated_recorder.read(0, event) == RF_MOD_EVENT_EMPTY, "Binding reported an unconsumed file");
    const auto context = generated_recorder.enter("quick-battle");
    require(!generated_recorder.file(generated, RF_MOD_BHS_READ), "Non-XML read attributed to the rules fragment");
    require(!generated_recorder.file(LR"(D:\Temp\RoNFixes-Rules-2\rules.xml)", RF_MOD_XML_PARSED),
        "An unrelated temporary file was attributed");
    const auto parsed = generated_recorder.file(generated, RF_MOD_XML_PARSED);
    require(parsed && parsed->context_instance == context.context_instance &&
        parsed->source == RF_MOD_ADDITIVE_RULES_PARSED && parsed->origin == RF_MOD_ORIGIN_LOCAL &&
        std::string_view(parsed->package) == "Test Pack" && std::string_view(parsed->file) == "Data/rules.patch.xml",
        "Generated rules did not identify their package fragment after XML parsing");
    require(!generated_recorder.file(generated, RF_MOD_XML_PARSED), "Repeated generated parse published twice");
    generated_recorder.forget_generated_rules(generated);
    generated_recorder.enter("quick-battle");
    require(!generated_recorder.file(generated, RF_MOD_XML_PARSED), "Released snapshot still attributed");
    std::cout << "Mod observation contracts passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
