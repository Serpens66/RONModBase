#include "game/ee2024/group_append.hpp"
#include "game/ee2024/map_target_input.hpp"

#include <cstring>

namespace rf::group_append {
namespace {
constexpr std::uintptr_t slots_rva = 0x8bfeb0;
constexpr std::uintptr_t uids_rva = 0x8bffb0;
constexpr std::uintptr_t owner_rva = 0x806354;
constexpr std::uintptr_t count_rva = 0x8ae5fb;

using AddGroup = int(__thiscall*)(void*, const void*);
using AddCommand = int(__thiscall*)(void*, const std::uint8_t*, std::int16_t);
std::uintptr_t bound_image{};
std::uintptr_t command_image{};
void* original{};
void* original_command{};
bool restore_sent_cache{};

template<class T>
T read(std::uintptr_t address) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

template<class T>
void write(std::uintptr_t address, const T& value) noexcept {
    std::memcpy(reinterpret_cast<void*>(address), &value, sizeof(value));
}

int __fastcall append_group(void* package, void*, const void* group) {
    const auto append = reinterpret_cast<AddGroup>(original);
    map_target_input::observe_group(package, group);
    // The native null-group return precedes all cache access.
    if (!restore_sent_cache || !group) return append(package, group);

    const auto before = read_sent_cache(bound_image);
    const auto added = append(package, group);
    if (!added && read_sent_cache(bound_image) != before)
        write_sent_cache(bound_image, before);
    return added;
}

int __fastcall append_command(void* package, void*, const std::uint8_t* payload, std::int16_t size) {
    if (map_target_input::capture_command(package, payload, size)) return 1;
    return reinterpret_cast<AddCommand>(original_command)(package, payload, size);
}
}

SentCache read_sent_cache(std::uintptr_t image) noexcept {
    return {read<decltype(SentCache::slots)>(image + slots_rva),
            read<decltype(SentCache::uids)>(image + uids_rva),
            read<decltype(SentCache::owner)>(image + owner_rva),
            read<decltype(SentCache::count)>(image + count_rva)};
}

void write_sent_cache(std::uintptr_t image, const SentCache& cache) noexcept {
    write(image + slots_rva, cache.slots);
    write(image + uids_rva, cache.uids);
    write(image + owner_rva, cache.owner);
    write(image + count_rva, cache.count);
}

HookRequest plan() {
    return {"native group append", entry_rva, {0x55,0x8b,0xec,0x6a,0xff},
        HookKind::inline_hook, reinterpret_cast<void*>(append_group), &original, "native_group_append", "ronmodbase"};
}

HookRequest command_plan() {
    return {"native command append entry", command_entry_rva,
        {0x55,0x8b,0xec,0x83,0xe4,0xf8,0x56,0x8b,0xf1,0x57}, HookKind::inline_hook,
        reinterpret_cast<void*>(append_command), &original_command, "command_outbox", "ronmodbase"};
}

void bind(std::uintptr_t image) noexcept { bound_image = image; }
void bind_command(std::uintptr_t image) noexcept { command_image = image; }

void unbind() noexcept {
    bound_image = 0;
    command_image = 0;
    restore_sent_cache = false;
}

void restore_sent_cache_on_failure() noexcept { restore_sent_cache = true; }

int append_original(std::uintptr_t image, void* package, const void* group) {
    // Grouped outbox calls own the enclosing package-and-cache rollback.
    if (bound_image)
        return image == bound_image && original ? reinterpret_cast<AddGroup>(original)(package, group) : 0;
    return reinterpret_cast<AddGroup>(image + entry_rva)(package, group);
}

int append_command_original(std::uintptr_t image, void* package, const std::uint8_t* payload, std::int16_t size) {
    if (command_image)
        return image == command_image && original_command ? reinterpret_cast<AddCommand>(original_command)(package, payload, size) : 0;
    return reinterpret_cast<AddCommand>(image + command_entry_rva)(package, payload, size);
}

}
