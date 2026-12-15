#include "game/ee2024/scenario_import.hpp"
#include "game/ee2024/map_size_profiles.hpp"
#include "core/platform.hpp"
#include "hooks/preserve_thread_state.hpp"

#include <algorithm>
#include <cstring>
#include <span>

namespace rf::scenario_import {
namespace {
constexpr unsigned read_result = 0x5b1622;
constexpr unsigned chunk_header_size = 8;
constexpr char feature[] = "scenario_import_axes";
using Bytes = std::span<const std::uint8_t>;

std::uintptr_t image;

template<class T>
T read(const void* ptr) noexcept {
    T value;
    std::memcpy(&value, ptr, sizeof value);
    return value;
}

struct Chunk {
    Bytes payload;
    std::uint16_t tag{};
    std::uint16_t children{};
};

bool take_chunk(Bytes& bytes, Chunk& out) noexcept {
    if (bytes.size() < chunk_header_size) return false;
    const auto length = read<std::uint32_t>(bytes.data());
    if (length < chunk_header_size || length > bytes.size()) return false;
    out = {bytes.subspan(chunk_header_size, length - chunk_header_size),
           read<std::uint16_t>(bytes.data() + 4), read<std::uint16_t>(bytes.data() + 6)};
    bytes = bytes.subspan(length);
    return true;
}

struct Raster {
    unsigned width{}, height{};
    unsigned count{};
    std::size_t data_size{};
    bool axes{};
};

bool raster_data(Chunk raster, std::uint16_t info_tag, unsigned bytes_per_cell, Raster& out) noexcept {
    auto children = raster.payload;
    Chunk metadata{}, data{};
    if (raster.children < 2 || !take_chunk(children, metadata) || metadata.tag != info_tag ||
        metadata.payload.size() < sizeof(std::uint32_t) || !take_chunk(children, data)) return false;
    const auto count = read<std::uint32_t>(metadata.payload.data());
    if (info_tag == 0x11 && count > data.payload.size() / bytes_per_cell) return false;
    const bool has_axes = metadata.payload.size() >= 3 * sizeof(std::uint32_t);
    if (!has_axes && info_tag == 0x0f) return false;
    out = {has_axes ? read<std::uint32_t>(metadata.payload.data() + 4) : 0,
           has_axes ? read<std::uint32_t>(metadata.payload.data() + 8) : 0, count, data.payload.size(), has_axes};
    return true;
}

bool terrain_supported(Chunk terrain) noexcept {
    Raster world{}, tiles{};
    bool has_world{}, has_tiles{};
    Bytes children = terrain.payload;
    for (unsigned index = 0; index < terrain.children; ++index) {
        Chunk child{};
        if (!take_chunk(children, child)) return false;
        switch (child.tag) {
        case 0x0c:
        case 0x43:
        case 0x58:
            if (has_world || has_tiles || !raster_data(child, 0x0f, 4, world) ||
                !map_size_profiles::Dispatch::permits_scenario_map(image, world.width, world.height) ||
                world.width * world.height > world.data_size / 4 ||
                (child.tag == 0x58 && world.count != world.width * world.height)) return false;
            world.count = world.width * world.height;
            has_world = true;
            break;
        case 0x0e:
        case 0x44:
            if (!has_world || has_tiles || !raster_data(child, 0x11, 2, tiles) ||
                tiles.count > world.count * 16 || (child.tag == 0x44 && tiles.count != world.count * 16) ||
                (tiles.axes && (tiles.width != world.width * 4 || tiles.height != world.height * 4)))
                return false;
            has_tiles = true;
            break;
        case 0x59:
            if (!has_world || child.payload.size() < (world.width * 4 + 1) * (world.height * 4 + 1) * sizeof(float))
                return false;
            break;
        }
    }
    return has_world;
}

bool supported(Bytes bytes) noexcept {
    Chunk root{};
    if (!take_chunk(bytes, root) || !bytes.empty()) return false;
    auto children = root.payload;
    bool seen_terrain{};
    for (unsigned index = 0; index < root.children; ++index) {
        Chunk child{};
        if (!take_chunk(children, child)) return false;
        if (child.tag != 2) continue;
        if (seen_terrain || !terrain_supported(child)) return false;
        seen_terrain = true;
    }
    return true;
}

void check_read(safetyhook::Context& context) noexcept {
    auto* frame = reinterpret_cast<std::uint8_t*>(context.ebp);
    const auto length = read<int>(frame - 0x68);
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(context.esi);
    if (length > 0 && context.eax == static_cast<unsigned>(length) && bytes &&
        supported({bytes, static_cast<std::size_t>(length)})) return;

    // A zero length leaves the native ChunkRead unopened. The importer
    // closes its file and frees the buffer through the stock error path.
    const int rejected = 0;
    std::memcpy(frame - 0x68, &rejected, sizeof rejected);
    const PreserveThreadState preserve;
    runtime_event("Scenario import declined before opening terrain chunks: invalid stream or map dimensions");
}
}

std::array<HookRequest, 2> plans(std::uintptr_t base) {
    image = base;
    return {{
        {"scenario import size and terrain check", read_result, {0xff,0x75,0x98,0x8d,0x4d,0xd8},
         HookKind::mid_hook, reinterpret_cast<void*>(check_read), nullptr, feature, "ronmodbase"},
        {"scenario read result source", read_result - 5, {0xe8,0x2e,0x90,0x08,0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    }};
}
}
