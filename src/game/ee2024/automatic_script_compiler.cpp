#include "automatic_script_compiler.hpp"
#include "selection_call.hpp"
#include "hooks/preserve_thread_state.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <limits>
#include <stdexcept>
#include <utility>
#include <windows.h>

namespace rf::automatic_script_compiler {
namespace {
constexpr unsigned compiler_rva = 0x5bf160;
constexpr unsigned compiler_instance_rva = 0xab6a90;
constexpr unsigned module_id_rva = 0x8c2311;
constexpr unsigned files_rva = 0x88cba0;
constexpr unsigned unload_file_rva = 0x5c4980;
constexpr unsigned save_localization_rva = 0x627480;
constexpr unsigned save_localization_call_rva = 0x5c098a;

struct EngineString {
    const void* data;
    std::uint16_t constant_length, offset, length;
    std::uint8_t flags, module;
    std::uint32_t hash, case_insensitive_hash;
};
static_assert(sizeof(EngineString) == 20 && offsetof(EngineString, flags) == 10);

struct NativeList {
    const void* table;
    int count;
    int capacity;
    int growth;
    const std::byte* const* list;
};
static_assert(offsetof(NativeList, list) == 0x10);

const NativeList& files(std::uintptr_t image) noexcept {
    return *reinterpret_cast<const NativeList*>(image + files_rva);
}

std::wstring_view text(const EngineString& value) noexcept {
    if (!value.data || !value.length) return {};
    const auto* first = (value.flags & 1) ? static_cast<const wchar_t*>(value.data)
        : *static_cast<const wchar_t* const*>(value.data);
    return first ? std::wstring_view(first + value.offset, value.length) : std::wstring_view{};
}

bool same(std::wstring_view left, std::wstring_view right) noexcept {
    return !left.empty() && left.size() == right.size() &&
        CompareStringOrdinal(left.data(), static_cast<int>(left.size()), right.data(),
                             static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

const EngineString& file_name(const std::byte* file) noexcept {
    return *reinterpret_cast<const EngineString*>(file + 0x6c);
}

thread_local bool compiling{};
thread_local Resolver current_resolver{};
thread_local EngineString resolved_xml{};
std::uintptr_t native_save{};
std::uintptr_t resolver_image{};

struct CompileScope {
    explicit CompileScope(Resolver resolver) noexcept {
        compiling = true;
        current_resolver = resolver;
    }
    ~CompileScope() {
        current_resolver = {};
        compiling = false;
    }
};

const wchar_t* resolve_path(std::wstring_view requested) noexcept {
    if (const auto* path = current_resolver.resolve(current_resolver.owner, requested); path && *path) return path;
    return current_resolver.missing_file;
}

void resolve_bhs_open(safetyhook::Context& context) noexcept {
    if (!current_resolver.resolve) return;
    const PreserveThreadState preserve;
    auto& filename = *reinterpret_cast<const wchar_t**>(context.esp);
    filename = resolve_path(filename ? std::wstring_view(filename) : std::wstring_view{});
}

const EngineString* xml_argument(const EngineString* native) noexcept {
    const auto* path = resolve_path(native ? text(*native) : std::wstring_view{});
    const auto length = std::wcslen(path);
    if (length > std::numeric_limits<std::uint16_t>::max()) path = current_resolver.missing_file;
    const auto size = static_cast<std::uint16_t>(std::wcslen(path));
    resolved_xml = {path, size, 0, size, 1,
        *reinterpret_cast<const std::uint8_t*>(resolver_image + module_id_rva), 0, 0};
    return &resolved_xml;
}

void resolve_xml_exists(safetyhook::Context& context) noexcept {
    if (!current_resolver.resolve) return;
    const PreserveThreadState preserve;
    context.ecx = reinterpret_cast<std::uintptr_t>(xml_argument(reinterpret_cast<const EngineString*>(context.ecx)));
}

void resolve_xml_open(safetyhook::Context& context) noexcept {
    if (!current_resolver.resolve && !current_resolver.observe_localization) return;
    const PreserveThreadState preserve;
    auto& filename = *reinterpret_cast<const EngineString**>(context.esp + sizeof(void*));
    if (current_resolver.resolve) filename = xml_argument(filename);
    if (filename && current_resolver.observe_localization)
        current_resolver.observe_localization(current_resolver.owner, text(*filename));
}

void __fastcall save_localization(void* xml, void*) {
    // LexerFileEntry::close_localize still releases its document and root.
    // Automatic compilation consumes translations without modifying the source package.
    if (!compiling) reinterpret_cast<void (__thiscall *)(void*)>(native_save)(xml);
}
}

HookRequest localization_plan(std::uintptr_t image) {
    native_save = image + save_localization_rva;
    return {"keep the localization XML of an automatic BHS read-only", save_localization_call_rva,
        {0xe8, 0xf1, 0x6a, 0x06, 0x00}, HookKind::bytes, nullptr, nullptr, "automatic_game_scripts", "ronmodbase",
        selection_call::bytes(image + save_localization_call_rva, reinterpret_cast<std::uintptr_t>(save_localization))};
}

std::array<HookRequest, 6> resolve_plans(std::uintptr_t image) {
    resolver_image = image;
    constexpr auto feature = "automatic_game_scripts";
    std::vector<std::uint8_t> include_call{0xff, 0x15, 0, 0, 0, 0};
    const auto wfsopen_iat = image + 0x6c55a0;
    std::memcpy(include_call.data() + 2, &wfsopen_iat, sizeof(wfsopen_iat));
    return {{
        {"resolve BHS beside the including file", 0x5c0079, {0xff,0xd6,0x8b,0xf0,0x83,0xc4,0x0c}, HookKind::mid_hook,
            reinterpret_cast<void*>(resolve_bhs_open), nullptr, feature, "ronmodbase"},
        {"resolve direct BHS input", 0x5c00f7, {0xff,0xd6,0x8b,0xf0,0x83,0xc4,0x0c}, HookKind::mid_hook,
            reinterpret_cast<void*>(resolve_bhs_open), nullptr, feature, "ronmodbase"},
        {"resolve BHS from an Include directory", 0x5c01d3, std::move(include_call), HookKind::mid_hook,
            reinterpret_cast<void*>(resolve_bhs_open), nullptr, feature, "ronmodbase"},
        {"probe staged BHS directory localization", 0x5c21e2, {0xe8,0xb9,0xae,0x06,0x00}, HookKind::mid_hook,
            reinterpret_cast<void*>(resolve_xml_exists), nullptr, feature, "ronmodbase"},
        {"open staged BHS file localization", 0x5c2221, {0xe8,0x1a,0x45,0x08,0x00}, HookKind::mid_hook,
            reinterpret_cast<void*>(resolve_xml_open), nullptr, feature, "ronmodbase"},
        {"open staged BHS directory localization", 0x5c22c3, {0xe8,0x78,0x44,0x08,0x00}, HookKind::mid_hook,
            reinterpret_cast<void*>(resolve_xml_open), nullptr, feature, "ronmodbase"}
    }};
}

std::wstring_view source_name(const void* script_file) noexcept {
    return script_file ? text(file_name(static_cast<const std::byte*>(script_file))) : std::wstring_view{};
}

const void* at_index(std::uintptr_t image, std::uint32_t file_index) noexcept {
    const auto& registry = files(image);
    return registry.list && registry.count > 0 && file_index < static_cast<std::uint32_t>(registry.count)
        ? registry.list[file_index] : nullptr;
}

bool can_preflight(std::uintptr_t image) noexcept {
    std::array<std::uint8_t, 13> expected{0x56,0x8b,0x35,0,0,0,0,0x83,0xee,0x01,0x57,0x8b,0xf9};
    const auto count = image + files_rva + 4;
    std::memcpy(expected.data() + 3, &count, sizeof(count));
    return !compiling && files(image).count == 0 && std::equal(expected.begin(), expected.end(),
        reinterpret_cast<const std::uint8_t*>(image + unload_file_rva));
}

bool active() noexcept { return compiling; }

void discard_preflight(std::uintptr_t image) noexcept {
    // The preflight begins with an empty registry. Unload the tail first so
    // none of the remaining entries moves to a different index.
    const auto unload = reinterpret_cast<int (__fastcall *)(const void*)>(image + unload_file_rva);
    const auto& registry = files(image);
    while (registry.count > 0) {
        const auto* file = registry.list[registry.count - 1];
        if (!file || unload(file)) break;
    }
}

Binding bind(std::uintptr_t image, std::uint32_t file_index, std::wstring_view scenario) noexcept {
    const auto* file = static_cast<const std::byte*>(at_index(image, file_index));
    if (source_name(file).empty()) return {};
    const auto& scripts = *reinterpret_cast<const NativeList*>(file + 0x1c);
    if (!scripts.list) return {};
    for (int script = 0; script < scripts.count; ++script) {
        const auto* item = scripts.list[script];
        if (!item) continue;
        const auto* name = reinterpret_cast<const EngineString*>(item + 0xac);
        if (same(text(*name), scenario)) return {name, &file_name(file)};
    }
    return {};
}

Binding bind(std::uintptr_t image, const Source& source) noexcept {
    if (!same(source_name(at_index(image, source.file_index)), source.file)) return {};
    return rf::automatic_script_compiler::bind(image, source.file_index, source.scenario);
}

Result compile(std::uintptr_t image, const std::filesystem::path& logical_source, Resolver resolver) {
    const auto& native_path = logical_source.native();
    if (compiling || native_save != image + save_localization_rva || !logical_source.is_absolute() ||
        (resolver.resolve && (image != resolver_image || !resolver.missing_file || !*resolver.missing_file ||
            std::wcslen(resolver.missing_file) > std::numeric_limits<std::uint16_t>::max())) ||
        native_path.size() > std::numeric_limits<std::uint16_t>::max() || native_path.contains(L'\0'))
        throw std::invalid_argument("Invalid automatic BHS source");
    const auto call = selection_call::bytes(image + save_localization_call_rva,
        reinterpret_cast<std::uintptr_t>(save_localization));
    if (!std::equal(call.begin(), call.end(),
        reinterpret_cast<const std::uint8_t*>(image + save_localization_call_rva)))
        throw std::runtime_error("Automatic BHS localization guard is inactive");

    const auto before = files(image).count;
    const auto length = static_cast<std::uint16_t>(native_path.size());
    const EngineString path{native_path.c_str(), length, 0, length, 1,
        *reinterpret_cast<const std::uint8_t*>(image + module_id_rva), 0, 0};
    using NativeCompile = int (__thiscall *)(void*, const EngineString*, int);
    const CompileScope scoped(resolver);
    const int status = reinterpret_cast<NativeCompile>(image + compiler_rva)(
        reinterpret_cast<void*>(image + compiler_instance_rva), &path, 1);

    Result result;
    const auto& registry = files(image);
    const auto scenario = logical_source.stem().native();
    for (int index = before; index < registry.count; ++index) {
        const auto registered = source_name(registry.list[index]);
        if (registered.empty()) continue;
        result.added_files.push_back(static_cast<std::uint32_t>(index));
        if (status == 0 && same(registered, native_path)) {
            Source root{static_cast<std::uint32_t>(index), std::wstring(registered), scenario};
            if (bind(image, root).name) result.root = std::move(root);
        }
    }
    return result;
}

}
