#include "artifact.hpp"
#include "context.hpp"
#include "core/module.hpp"
#include "mods/runtime_observation.hpp"
#include <cstddef>
#include <intrin.h>
#include <iterator>
#include <string_view>

namespace rf::mod_observation {
namespace {
// The observation sites leave native I/O and parser ownership with the game.
constexpr std::uint32_t xml_loaded = 0x627e08;
constexpr std::uint32_t bhs_read = 0x5bbfe0;
constexpr std::uint32_t tga_decoded = 0x112d3f;
constexpr std::uint32_t scenario_read = 0x5b1622;

class PreserveThreadState {
    alignas(16) unsigned char floating_[512];
    const DWORD last_error_;
public:
    PreserveThreadState() noexcept : last_error_(GetLastError()) { _fxsave(floating_); }
    ~PreserveThreadState() noexcept { SetLastError(last_error_); _fxrstor(floating_); }
};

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
    mods::observe_opened_file(path, RF_MOD_XML_PARSED);
}

void record_bhs(safetyhook::Context& context) noexcept {
    // Disk fread uses size=1, count=EBX. The in-memory lexer uses a separate
    // branch. Ignore partial/empty reads and observe before closing FILE.
    if (!context.eax || context.eax != context.ebx) return;
    const auto path = native_filename(*reinterpret_cast<const NativeString*>(context.esi));
    if (path.empty()) return;
    PreserveThreadState native_state;
    mods::observe_opened_file(path, RF_MOD_BHS_READ);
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
    const auto length = *reinterpret_cast<const std::int32_t*>(context.ebp - 0x68);
    if (length <= 0 || context.eax != static_cast<std::uint32_t>(length)) return;
    const auto path = native_filename(*reinterpret_cast<const NativeString*>(context.ebp - 0x150));
    if (path.empty()) return;
    PreserveThreadState native_state;
    mods::observe_opened_file(path, RF_MOD_SCENARIO_READ);
}
}

ModuleCheck check(const BuildIdentity& identity) {
    return is_ee2024(identity) ? ModuleCheck{Status::ok, "Observe native XML, BHS, TGA and scenario consumption"}
                              : ModuleCheck{Status::unsupported_build, "Unsupported mod observation build"};
}

std::vector<HookRequest> hooks(const BuildIdentity& identity) {
    std::vector<HookRequest> requests{
        {"mod_xml_parsed", xml_loaded, {0x8b, 0x75, 0xe8, 0x8b, 0x7d, 0xec},
         HookKind::mid_hook, reinterpret_cast<void*>(record_xml)},
        {"mod_bhs_read", bhs_read, {0xff, 0x76, 0x54, 0x89, 0x46, 0x58},
         HookKind::mid_hook, reinterpret_cast<void*>(record_bhs)},
        {"mod_tga_decoded", tga_decoded, {0x8b, 0x7d, 0x24, 0x33, 0xf6},
         HookKind::mid_hook, reinterpret_cast<void*>(record_tga)},
        {"mod_scenario_read", scenario_read, {0xff, 0x75, 0x98, 0x8d, 0x4d, 0xd8},
         HookKind::mid_hook, reinterpret_cast<void*>(record_scenario)}
    };
    auto contexts = context_hooks(identity);
    requests.insert(requests.end(), std::make_move_iterator(contexts.begin()), std::make_move_iterator(contexts.end()));
    auto artifacts = artifact_hooks(identity);
    requests.insert(requests.end(), std::make_move_iterator(artifacts.begin()), std::make_move_iterator(artifacts.end()));
    return requests;
}
}
