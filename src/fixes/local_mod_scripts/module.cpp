#include "core/module.hpp"
#include "core/platform.hpp"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string_view>

namespace rf::local_mod_scripts {
namespace {
constexpr std::uint32_t path_site = 0x1c117b;
constexpr std::uint32_t skip_item = 0x1c1299;
constexpr std::size_t setup_frame_offset = 0x50;
constexpr std::size_t package_frame_offset = 0x5c;
constexpr std::size_t setup_flags_offset = 0x1f24;
constexpr std::uint8_t solo_setup_flag = 2;
constexpr std::size_t workshop_id_low_offset = 0x08;
constexpr std::size_t workshop_id_high_offset = 0x0c;
constexpr std::size_t package_directory_offset = 0x124;
constexpr std::size_t package_storage_offset = 0x140;
constexpr std::uint32_t local_mod_storage = 7;
constexpr std::size_t scenario_name_bytes = 180;
constexpr std::wstring_view mods_prefix = L"mods\\";
constexpr std::wstring_view scenario_prefix = L"scenario\\";
std::uintptr_t module_base;
std::atomic_flag invalid_path_reported;

struct SkyStringView {
    const wchar_t* text;
    char* narrow;
    std::uint32_t length;
    std::uint32_t allocated;
};
static_assert(sizeof(SkyStringView) == 16 && offsetof(SkyStringView, length) == 8);

template<class T>
const T& read_field(std::uintptr_t address) {
    return *reinterpret_cast<const T*>(address);
}

void preserve_local_script_path(safetyhook::Context& context) {
    const auto setup = read_field<std::uintptr_t>(context.ebp - setup_frame_offset);
    const auto package = read_field<std::uintptr_t>(context.ebp - package_frame_offset);
    const auto& original = read_field<SkyStringView>(context.eax);
    if (!(read_field<std::uint8_t>(setup + setup_flags_offset) & solo_setup_flag) ||
        read_field<std::uint32_t>(package + package_storage_offset) != local_mod_storage ||
        read_field<std::uint32_t>(package + workshop_id_low_offset) ||
        read_field<std::uint32_t>(package + workshop_id_high_offset)) return;
    if (!original.text || original.length < scenario_prefix.size() + 4) return;
    const std::wstring_view relative(original.text, original.length);
    if (!relative.starts_with(scenario_prefix) || !relative.ends_with(L".bhs")) return;

    const auto& directory = read_field<SkyStringView>(package + package_directory_offset);
    // The displaced push [eax] reads only the text pointer. The wide
    // constructor immediately copies the text into its own storage.
    static thread_local wchar_t path[scenario_name_bytes];
    static thread_local const wchar_t* constructor_input;
    if (directory.text && directory.length && directory.length < scenario_name_bytes &&
        relative.size() < scenario_name_bytes) {
        const auto size = mods_prefix.size() + directory.length + 1 + relative.size();
        if (size < scenario_name_bytes) {
            auto* next = path;
            next += mods_prefix.copy(next, mods_prefix.size());
            next += std::wstring_view(directory.text, directory.length).copy(next, directory.length);
            *next++ = L'\\';
            next += relative.copy(next, relative.size());
            *next = L'\0';
            const auto bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1,
                                                   nullptr, 0, nullptr, nullptr);
            if (bytes > 0 && static_cast<std::size_t>(bytes) <= scenario_name_bytes) {
                constructor_input = path;
                context.eax = reinterpret_cast<std::uintptr_t>(&constructor_input);
                return;
            }
        }
    }

    // The chooser's native String::fill is unbounded for this 180-byte field.
    // Take its existing skip-and-cleanup branch before adding the list entry.
    if (!invalid_path_reported.test_and_set())
        runtime_event("local_mod_scripts: skipped invalid path or path beyond 179 UTF-8 bytes");
    context.eip = module_base + skip_item;
}
}

ModuleCheck check(const BuildIdentity& identity) {
    return is_ee2024(identity) ? ModuleCheck{Status::ok, "Preserve the selected local package in Solo BHS paths"}
                              : ModuleCheck{Status::unsupported_build, "Unsupported mod-script build"};
}

std::vector<HookRequest> hooks(const BuildIdentity&) {
    module_base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    constexpr std::uint8_t cleanup[] = {0xc6,0x45,0xfc,0x1a,0x85,0xdb,0x74,0x25,0x83,0x7d,0x08,0x00,0x76,0x0a};
    if (std::memcmp(reinterpret_cast<const void*>(module_base + skip_item), cleanup, sizeof(cleanup)))
        throw std::runtime_error("Local BHS file-list cleanup differs");
    return {{"local_solo_script_path", path_site, {0x51,0x8d,0x4d,0xc8,0xff,0x30,0xe8,0x4a,0xdf,0x45,0x00},
             HookKind::mid_hook, reinterpret_cast<void*>(preserve_local_script_path)}};
}
}
