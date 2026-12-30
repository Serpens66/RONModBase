#include "artifact.hpp"
#ifdef RONMODBASE_LOAD_PROBE
#include "load_probe.hpp"
#endif
#include "context.hpp"
#include "module.hpp"
#include "hooks/preserve_thread_state.hpp"
#include "mods/runtime_observation.hpp"
#include <atomic>
#include <cstddef>
#include <iterator>
#include <string_view>

namespace rf::additive_mods { void confirm_virtual_xml(const wchar_t*) noexcept; }

namespace rf::mod_observation {
namespace {
// The observation sites leave native I/O and parser ownership with the game.
constexpr std::uint32_t xml_loaded = 0x627e08;
constexpr std::uint32_t bhs_read = 0x5bbfe0;
constexpr std::uint32_t tga_decoded = 0x112d3f;
constexpr std::uint32_t scenario_read = 0x5b1622;
std::atomic<mods::ObserveGameplayInput> observe_gameplay_input;
std::atomic<mods::ObserveGameplayInputV2> observe_gameplay_input_v2;
std::atomic<mods::ScenarioGuard> scenario_guard;

// Read by the game's own string routines at both source paths. An owned
// string's first pointer addresses StringGuts; its first field is the text.
struct NativeString {
    const void* backing;
    std::uint16_t constant_length;
    std::uint16_t offset;
    std::uint16_t length;
    std::uint8_t flags;
};
static_assert(offsetof(NativeString, offset) == 6 && offsetof(NativeString, length) == 8 &&
              offsetof(NativeString, flags) == 10);

std::wstring_view native_filename(const NativeString& name) noexcept {
    if (!name.backing || !name.length) return {};
    const auto* text = (name.flags & 1)
        ? static_cast<const wchar_t*>(name.backing)
        : *static_cast<const wchar_t* const*>(name.backing);
    if (!text) return {};
    return {text + name.offset, name.length};
}

void record_xml(safetyhook::Context& context) noexcept {
    // EBP+0x0c retains the NUL-terminated pointer passed to SysAllocString.
    // Its owner is still live even though the duplicate VARIANT was cleared.
    const auto* path = *reinterpret_cast<const wchar_t* const*>(context.ebp + 0x0c);
    if (!path || !*path) return;
    PreserveThreadState native_state;
#ifdef RONMODBASE_LOAD_PROBE
    xml_load_test::event("parsed", path);
#endif
    additive_mods::confirm_virtual_xml(path);
    mods::observe_opened_file(path, RF_MOD_XML_PARSED);
}

void record_gameplay_read(RoNFixesModFileSource source, std::wstring_view path, const std::uint8_t* bytes,
                          std::uint32_t count) noexcept {
    const auto observe = observe_gameplay_input.load(std::memory_order_acquire);
    const auto observe_v2 = observe_gameplay_input_v2.load(std::memory_order_acquire);
    if (!observe && !observe_v2 && (path.empty() || !bytes)) return;
    PreserveThreadState native_state;
    if (observe) observe(source, bytes, count);
    if (observe_v2) {
        const auto observed_path = bytes ? path : std::wstring_view{};
        observe_v2(source, observed_path.empty() ? nullptr : observed_path.data(),
                   static_cast<std::uint32_t>(observed_path.size()), bytes, count);
    }
    if (bytes && !path.empty()) mods::observe_opened_file(path, source);
}

void record_bhs(safetyhook::Context& context) noexcept {
    // Only the disk branch reaches this site. EDI still holds the fread buffer.
    if (!context.eax && !context.ebx) return;
    if (context.eax != context.ebx) {
        record_gameplay_read(RF_MOD_BHS_READ, {}, nullptr, 0);
        return;
    }
    const auto path = native_filename(*reinterpret_cast<const NativeString*>(context.esi));
    record_gameplay_read(RF_MOD_BHS_READ, path, reinterpret_cast<const std::uint8_t*>(context.edi), context.eax);
}

void record_tga(safetyhook::Context& context) noexcept {
    // The full synchronous decode just returned. The first argument was
    // used as-is by Filemap::open_read and is owned by the caller.
    const auto* name = *reinterpret_cast<const NativeString* const*>(context.ebp + 8);
    if (!name) return;
    const auto path = native_filename(*name);
    if (path.empty()) return;
    PreserveThreadState native_state;
    mods::observe_opened_file(path, RF_MOD_TGA_DECODED);
}

void record_scenario(safetyhook::Context& context) noexcept {
    // CloudFile::read has just returned; the requested chunk length is in
    // the frame. Use File::name, which reflects its own final path resolution.
    auto& length = *reinterpret_cast<std::int32_t*>(context.ebp - 0x68);
    // ESI is the allocation passed both to CloudFile::read and ChunkRead::init.
    const bool complete = length > 0 && context.eax == static_cast<std::uint32_t>(length) && context.esi;
    const auto* bytes = complete ? reinterpret_cast<const std::uint8_t*>(context.esi) : nullptr;
    const auto count = complete ? context.eax : 0u;
    const auto path = complete ? native_filename(*reinterpret_cast<const NativeString*>(context.ebp - 0x150))
                               : std::wstring_view{};
    record_gameplay_read(RF_MOD_SCENARIO_READ, path, bytes, count);
    // Observe the actual read first. Zero leaves ChunkRead unopened and lets
    // the native importer close the file and release its own allocation.
    if (const auto guard = scenario_guard.load(std::memory_order_acquire); guard && !guard(bytes, count))
        length = 0;
}
}

void bind_scenario_guard(mods::ScenarioGuard guard) noexcept {
    scenario_guard.store(guard, std::memory_order_release);
}

void bind_gameplay_input(mods::ObserveGameplayInput observe) noexcept {
    observe_gameplay_input.store(observe, std::memory_order_release);
}

void bind_gameplay_input_v2(mods::ObserveGameplayInputV2 observe) noexcept {
    observe_gameplay_input_v2.store(observe, std::memory_order_release);
}

ModuleCheck check(const BuildIdentity& identity) {
    return is_ee2024(identity) ? ModuleCheck{Status::ok, "Observe native XML, BHS, TGA and scenario consumption"}
                              : ModuleCheck{Status::unsupported_build, "Unsupported mod observation build"};
}

namespace {
std::vector<HookRequest> gameplay_input_hooks() {
    return {
        {"mod_bhs_read", bhs_read, {0xff, 0x76, 0x54, 0x89, 0x46, 0x58},
         HookKind::mid_hook, reinterpret_cast<void*>(record_bhs)},
        {"mod_scenario_read", scenario_read, {0xff, 0x75, 0x98, 0x8d, 0x4d, 0xd8},
         HookKind::mid_hook, reinterpret_cast<void*>(record_scenario)}
    };
}
}

std::vector<HookRequest> replay_hooks(const BuildIdentity& identity) {
    auto requests = gameplay_input_hooks();
    auto artifacts = artifact_hooks(identity, true);
    requests.insert(requests.end(), std::make_move_iterator(artifacts.begin()), std::make_move_iterator(artifacts.end()));
    return requests;
}

std::vector<HookRequest> hooks(const BuildIdentity& identity) {
    std::vector<HookRequest> requests{
        {"mod_xml_parsed", xml_loaded, {0x8b, 0x75, 0xe8, 0x8b, 0x7d, 0xec},
         HookKind::mid_hook, reinterpret_cast<void*>(record_xml)},
        {"mod_tga_decoded", tga_decoded, {0x8b, 0x7d, 0x24, 0x33, 0xf6},
         HookKind::mid_hook, reinterpret_cast<void*>(record_tga)}
    };
    auto inputs = gameplay_input_hooks();
    requests.insert(requests.end(), std::make_move_iterator(inputs.begin()), std::make_move_iterator(inputs.end()));
    auto contexts = context_hooks(identity);
    requests.insert(requests.end(), std::make_move_iterator(contexts.begin()), std::make_move_iterator(contexts.end()));
    auto artifacts = artifact_hooks(identity);
    requests.insert(requests.end(), std::make_move_iterator(artifacts.begin()), std::make_move_iterator(artifacts.end()));
    return requests;
}
}
