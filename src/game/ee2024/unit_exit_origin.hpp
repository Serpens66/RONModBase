#pragma once

#include "hooks/preserve_thread_state.hpp"
#include "object_capacity.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>

namespace rf::unit_exit_origin {

enum class Holder { unavailable, none, unit, building };

struct Snapshot {
    int owner{-1};
    int slot{-1};
    std::uint16_t unit_uid{};
    int unit_type{-1};
    Holder holder{Holder::unavailable};
    int building_type{-1};
};

namespace detail {

constexpr std::uintptr_t world_global = 0x806188;
constexpr std::uintptr_t objects_global = 0x80618c;
constexpr std::uintptr_t game_global = 0x8061ec;
constexpr std::uintptr_t objects_rva = 0x80ab70;
constexpr std::uintptr_t units_rva = 0x80aeb0;
constexpr std::uintptr_t types_list = 0xa85dcc;
constexpr std::uintptr_t unit_vtable = 0x7417d0;
constexpr std::uintptr_t unit_data_vtable = 0x741b08;
constexpr std::uintptr_t build_vtable = 0x742174;
constexpr int owners = 10;
constexpr int list_stride = 0x1c;
// The z38 diagnostic is bounded independently of native get_inside.
constexpr int max_links = 400;

// The authenticated native caller holds the world alive. A failed copy still
// leaves the sample unavailable when a descriptor or object is unreadable.
template<class T>
std::optional<T> read(std::uintptr_t address, std::size_t offset = 0) noexcept {
    constexpr auto max_address = (std::numeric_limits<std::uintptr_t>::max)();
    if (!address || offset > max_address - address || sizeof(T) - 1 > max_address - address - offset) return {};
    T copy{};
    SIZE_T size{};
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address + offset),
                           &copy, sizeof(copy), &size) || size != sizeof(copy)) return {};
    return copy;
}

template<class T, std::size_t N>
T field(const std::array<std::byte, N>& bytes, std::size_t offset) noexcept {
    T value;
    std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}

struct NativeList {
    std::uint32_t vtable;
    int length;
    int capacity;
    std::uint32_t growth;
    std::uint32_t table;
};
static_assert(offsetof(NativeList, table) == 0x10);

inline std::uintptr_t entry(std::uintptr_t descriptor, std::uintptr_t vtable, int slot) noexcept {
    const auto list = read<NativeList>(descriptor);
    if (!list || list->vtable != vtable || slot < 0 || slot >= list->length || list->length > list->capacity ||
        static_cast<std::size_t>(slot) > (std::numeric_limits<std::size_t>::max)() / sizeof(std::uint32_t))
        return 0;
    return read<std::uint32_t>(list->table, static_cast<std::size_t>(slot) * sizeof(std::uint32_t)).value_or(0);
}

struct NativeType {
    std::uint32_t vtable;
    std::int32_t index;
};

inline int type_index(std::uintptr_t image, std::uintptr_t type, bool building) noexcept {
    const auto header = read<NativeType>(type);
    const auto primary_vtable = building ? 0x742b94 : 0x741fd4;
    if (!header || header->vtable != image + primary_vtable || header->index < 0) return -1;
    const auto index = header->index;
    const auto class_list = image + (building ? 0x80aa90 : 0x80a264);
    const auto class_ref = image + (building ? 0x8061f4 : 0x8061fc);
    const auto class_vtable = image + (building ? 0x724404 : 0x7243fc);
    // Types::list is embedded at Types+4. It contains the same pointer as the class array.
    return read<std::uint32_t>(class_ref).value_or(0) == class_list &&
           entry(class_list, class_vtable, index) == type &&
           entry(image + types_list, image + 0x743eec, index) == type ? index : -1;
}

using ObjectRecord = std::array<std::byte, 0x3f>;
using UnitRecord = std::array<std::byte, 0xb5>;

template<std::size_t N>
bool matches(const std::array<std::byte, N>& record, int owner, int slot) noexcept {
    return field<std::uint8_t>(record, 9) == owner && field<std::int16_t>(record, 0xa) == slot;
}

inline std::optional<ObjectRecord> object_at(std::uintptr_t image, object_capacity::Layout layout,
                                     int owner, int slot) noexcept {
    if (owner < 0 || owner >= owners || slot < 0 || slot >= layout.total()) return {};
    const bool building = slot >= layout.units;
    const auto mark = read<int>(image + objects_rva, (building ? 0x184 : 0x15c) + owner * 4);
    if (!mark || slot >= *mark || *mark > (building ? layout.total() : layout.units)) return {};
    const auto list = image + objects_rva + 4 + owner * list_stride;
    auto object = read<ObjectRecord>(entry(list, image + 0x7437e4, slot));
    const auto expected_vtable = image + (building ? build_vtable : unit_vtable);
    if (!object || !matches(*object, owner, slot) || field<std::uint32_t>(*object, 0) != expected_vtable)
        return {};
    return object;
}

inline std::optional<UnitRecord> unit_at(std::uintptr_t image, int owner, int slot, const ObjectRecord& object) noexcept {
    const auto list = image + units_rva + owner * list_stride;
    auto unit = read<UnitRecord>(entry(list, image + 0x741d00, slot));
    if (!unit || !matches(*unit, owner, slot)) return {};
    const auto vtable = field<std::uint32_t>(*unit, 0);
    if ((vtable != image + unit_vtable && vtable != image + unit_data_vtable) ||
        field<std::uint16_t>(*unit, 0x30) != field<std::uint16_t>(object, 0x30) ||
        field<std::uint32_t>(*unit, 0x18) != field<std::uint32_t>(object, 0x18)) return {};
    return unit;
}

} // namespace detail

// Only call synchronously from a verified native exit search. Do not retain native
// objects across calls or use this as a world/thread-admission API.
inline Snapshot capture(std::uintptr_t image, int owner, int slot, const void* type) noexcept {
    using namespace detail;
    Snapshot result{owner, slot};
    if (!image || owner < 0 || owner >= 8 || slot < 0 || !type) return result;

    const PreserveThreadState preserve;
    const auto world = read<std::uint32_t>(image + world_global).value_or(0);
    const auto game = read<std::uint32_t>(image + game_global).value_or(0);
    if (!world || !game || read<int>(game, 0x55c) != 0 ||
        read<std::uint32_t>(image + objects_global) != image + objects_rva) return result;

    // Reject a provisional/reconstructing object partition as well as a mismatched allocator.
    const auto* capacity = object_capacity::FreshInitialization::for_image(image);
    const auto* game_object = reinterpret_cast<const void*>(game);
    if (!read<int>(game, 0x6c0)) return result;
    const auto layout = capacity ? capacity->live_layout(game_object)
                                 : object_capacity::read_live_layout(image, game_object);
    if (!layout || slot >= layout->units) return result;

    const auto object = object_at(image, *layout, owner, slot);
    if (!object || field<std::uint32_t>(*object, 0x18) != reinterpret_cast<std::uintptr_t>(type)) return result;
    auto unit = unit_at(image, owner, slot, *object);
    const auto index = type_index(image, reinterpret_cast<std::uintptr_t>(type), false);
    if (!unit || index < 0) return result;

    const auto uid = field<std::uint16_t>(*unit, 0x30);
    const auto verified_origin = [&] {
        result.unit_uid = uid;
        result.unit_type = index;
    };
    bool current_active = (field<std::uint8_t>(*object, 8) & 1) != 0;
    if (current_active) verified_origin();

    auto current_owner = owner;
    auto current_slot = slot;
    for (int links = 0; ; ++links) {
        const auto parent_slot = field<std::int16_t>(*unit, 0x82);
        if (parent_slot < 0) {
            if (current_active) result.holder = links ? Holder::unit : Holder::none;
            break;
        }
        const auto parent_owner = field<std::int8_t>(*unit, 0xb4);
        if (links == max_links || (parent_slot == slot && parent_owner == owner)) break;

        const auto parent = object_at(image, *layout, parent_owner, parent_slot);
        // A reciprocal chain cannot cycle without revisiting the origin.
        if (!parent || field<std::int16_t>(*parent, 0x28) != current_slot ||
            field<std::int8_t>(*parent, 0x3e) != current_owner) break;
        const bool building = parent_slot >= layout->units;
        const auto parent_type = type_index(image, field<std::uint32_t>(*parent, 0x18), building);
        if (parent_type < 0) break;
        if (building) {
            if (!(field<std::uint8_t>(*parent, 8) & 1)) break;
            if (links == 0) verified_origin();
            result.holder = Holder::building;
            result.building_type = parent_type;
            break;
        }

        unit = unit_at(image, parent_owner, parent_slot, *parent);
        if (!unit) break;
        if (links == 0) verified_origin();
        current_owner = parent_owner;
        current_slot = parent_slot;
        current_active = (field<std::uint8_t>(*parent, 8) & 1) != 0;
    }

    if (read<std::uint32_t>(image + world_global) != world || read<std::uint32_t>(image + game_global) != game ||
        read<int>(game, 0x55c) != 0) return {owner, slot};
    return result;
}

} // namespace rf::unit_exit_origin
