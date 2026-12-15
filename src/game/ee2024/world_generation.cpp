#include "game/ee2024/world_generation.hpp"
#include "game/ee2024/mountain_site.hpp"

#include "game/ee2024/random_ranges.hpp"
#include "game/ee2024/terrain_blends.hpp"
#include "game/ee2024/world_layout.hpp"
#include "hooks/preserve_thread_state.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <intrin.h>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <utility>

namespace rf::world_generation {
namespace {

constexpr std::uintptr_t world_slot = 0x806188;
constexpr std::uintptr_t rng_slot = 0x806184;
constexpr std::uintptr_t tileset_slot = 0xa885f0;
constexpr std::uint32_t generator_site = 0x2985f8;
constexpr std::uint32_t generator_tail = 0x298a6b;
constexpr std::uint32_t fertile_site = 0x28bfb8;
constexpr std::uint32_t fix_site = 0x28c101;
constexpr std::uint32_t forest_site = 0x28c08b;
constexpr std::uint32_t forest_block_call = 0x2a2c14;
constexpr std::uint32_t set_blocked_at = 0x2b4900;
constexpr int path_scale = 4;
constexpr std::uint16_t blocked_bit = 0x4000;
constexpr std::uint16_t structural_block = 0x00c3;
constexpr std::size_t call_size = 5;
constexpr unsigned max_players = 8;
constexpr unsigned tile_stride = 28;
std::atomic<Dispatch*> installed{};

struct Ground {
    void* map{};
    std::uintptr_t image{};
    std::uintptr_t world{};
    std::uintptr_t tileset{};
    std::uintptr_t tiles{};
    int width{};
    int height{};
    std::vector<std::uint8_t> textures;
    std::uint32_t checksum{};
    std::vector<std::uint8_t> planned_regions;
    const ForestFilter* forest_filter{};
    std::vector<std::uint16_t> forest_blocks;
    std::uintptr_t forest_path_grid{};
    std::array<RONModBaseWorldStartV1, max_players> starts{};
    std::uint32_t start_count{};
    bool fresh_mountains{};
    bool mountains_reported{};
};

thread_local Ground* generation;
thread_local Ground completed_ground;
thread_local RONModBaseGeneratedMountainDiagnosticsV1 mountain_report;
thread_local std::uint64_t mountain_serial;

struct MapScope {
    Ground* previous;
    explicit MapScope(Ground& ground) noexcept : previous(std::exchange(generation, &ground)) {}
    ~MapScope() { generation = previous; }
};

template <class T>
T read(std::uintptr_t address, std::ptrdiff_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address + offset), sizeof(value));
    return value;
}

template <class T>
void write(std::uintptr_t address, std::ptrdiff_t offset, T value) noexcept {
    std::memcpy(reinterpret_cast<void*>(address + offset), &value, sizeof(value));
}

void bypass_large_world_start_assignment(safetyhook::Context& context) noexcept {
    // JL accepts the candidate by taking the existing native placement path.
    if (read<std::int32_t>(context.ebp, -0x50) > 100)
        context.eflags = (context.eflags & ~0x800u) | 0x80u;
}

void __fastcall make_map_hook(void* map, void*, int players, int style, int mode) {
    installed.load(std::memory_order_acquire)->make_map(map, players, style, mode);
}

void generator_hook(safetyhook::Context& context) noexcept {
    const auto* dispatch = installed.load(std::memory_order_acquire);
    if (!dispatch) return;
    const PreserveThreadState preserve;
    const auto map = read<std::uintptr_t>(context.ebp, -0x1c);
    if (!dispatch->try_generate(reinterpret_cast<void*>(map), reinterpret_cast<void*>(context.esi),
                               static_cast<int>(context.ebx)))
        return;

    write(map, 0x2c, 0);
    context.ebx = map;
    context.eip = dispatch->continuation();
}

template <std::uint32_t Site, std::uint32_t Target>
__declspec(noinline) void __fastcall terrain_hook(void* groups, void*) {
    const auto base = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - Site - call_size;
    const auto* dispatch = installed.load(std::memory_order_acquire);
    if (dispatch && Site == fix_site) dispatch->apply_ground();
    using Native = void(__thiscall*)(void*);
    reinterpret_cast<Native>(base + Target)(groups);
    if (dispatch) {
        dispatch->apply_ground();
        if constexpr (Site == fix_site) {
            dispatch->remove_hidden_trees(true);
            dispatch->distribute_oil();
        }
    }
}

void before_regions(safetyhook::Context&) noexcept {
    if (const auto* dispatch = installed.load(std::memory_order_acquire)) dispatch->remove_hidden_trees(false);
}

void observe_block(safetyhook::Context& context) noexcept {
    const auto* dispatch = installed.load(std::memory_order_acquire);
    if (!dispatch || !generation || generation->forest_blocks.empty()) return;
    const auto x = read<std::uintptr_t>(context.esp, 4);
    const auto y = read<std::uintptr_t>(context.esp, 8);
    if (!x || !y) return;
    dispatch->observe_block_write(context.ecx, read<std::uintptr_t>(context.esp), read<int>(x), read<int>(y),
                                  read<int>(context.esp, 12) != 0);
}

__declspec(noinline) void __fastcall forest_hook(void* groups, void*, int argument) {
    const auto base = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - forest_site - call_size;
    if (const auto* dispatch = installed.load(std::memory_order_acquire)) dispatch->filter_forest();
    using Native = void(__thiscall*)(void*, int);
    reinterpret_cast<Native>(base + 0x2a93b0)(groups, argument);
}

HookRequest replace_call(std::uintptr_t base, const char* name, std::uint32_t site,
                         std::vector<std::uint8_t> expected, std::uintptr_t target) {
    std::vector<std::uint8_t> call{0xe8, 0, 0, 0, 0};
    write(reinterpret_cast<std::uintptr_t>(call.data()), 1, target - (base + site + call_size));
    return {name, site, std::move(expected), HookKind::bytes, nullptr, nullptr, feature, "ronmodbase", std::move(call)};
}

template<std::uint32_t Site>
__declspec(noinline) void __fastcall guard_edge_canals(void* map, void*) {
    const auto base = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - Site - call_size;
    const auto world = read<std::uintptr_t>(base, world_slot);
    if (!world || !read<std::uintptr_t>(world, 0x134)) return;
    const auto width = read<int>(world);
    // The native routine assumes a square and uses two fixed 100-byte buffers.
    if (width < 3 || width > 100 || read<int>(world, 4) != width) return;
    using Native = void (__thiscall *)(void*);
    reinterpret_cast<Native>(base + 0x28b360)(map);
}

const Ground* current_ground(std::uintptr_t world) noexcept {
    const auto& ground = generation ? *generation : completed_ground;
    if (!world || ground.world != world || read<std::uintptr_t>(ground.image, world_slot) != world ||
        ground.tileset != read<std::uintptr_t>(ground.image, tileset_slot) ||
        ground.tiles != read<std::uintptr_t>(world, 0x134) ||
        ground.width != read<int>(world) || ground.height != read<int>(world, 4)) return nullptr;
    return &ground;
}

struct PathGrid {
    std::uintptr_t cells{};
    int width{};
    int height{};

    std::uintptr_t cell(int x, int y) const noexcept {
        return cells + (static_cast<std::size_t>(y) * width + x) * sizeof(std::uint16_t);
    }
};

PathGrid path_grid(std::uintptr_t world, int world_width, int world_height) noexcept {
    const PathGrid grid{read<std::uintptr_t>(world, 0x138), read<int>(world, 0x18), read<int>(world, 0x1c)};
    const auto count = static_cast<std::int64_t>(grid.width) * grid.height;
    if (!grid.cells || grid.width != static_cast<std::int64_t>(world_width) * path_scale ||
        grid.height != static_cast<std::int64_t>(world_height) * path_scale ||
        count != read<std::uint32_t>(world, 0x20) ||
        count > (std::numeric_limits<std::uintptr_t>::max() - grid.cells) / sizeof(std::uint16_t)) return {};
    return grid;
}

std::uint16_t path_cell_bit(int x, int y) noexcept {
    return static_cast<std::uint16_t>(1u << ((y % path_scale) * path_scale + x % path_scale));
}

std::uint32_t checksum(int width, int height, int variants, std::span<const std::byte> name,
                       std::span<const std::uint8_t> textures) noexcept {
    std::uint32_t hash = 2166136261u;
    const auto mix = [&](std::uint8_t byte) { hash = (hash ^ byte) * 16777619u; };
    for (const auto field : {width, height, variants})
        for (unsigned shift = 0; shift < 32; shift += 8)
            mix(static_cast<std::uint8_t>(static_cast<std::uint32_t>(field) >> shift));
    for (const auto byte : name) mix(std::to_integer<std::uint8_t>(byte));
    for (const auto texture : textures) mix(texture);
    return hash ? hash : 1;
}

// V1 stores dimensions, count, UTF-16 name length and the grid checksum before the name and cells.
struct SnapshotHeader {
    std::uint32_t width, height, variants, name_length, checksum;
};

template<bool Wipe>
void invalidate_ground(safetyhook::Context& context) noexcept {
    if constexpr (!Wipe) {
        if (context.ecx != completed_ground.world && (!generation || context.ecx != generation->world)) return;
    }
    const PreserveThreadState preserve;
    // World::wipe keeps the native tile allocation. World::init also runs on load.
    completed_ground = {};
    if (generation) {
        generation->world = 0;
        generation->textures.clear();
    }
}

}

Dispatch::~Dispatch() {
    auto* current = this;
    if (installed.compare_exchange_strong(current, nullptr, std::memory_order_release, std::memory_order_relaxed))
        completed_ground = {};
}

HookRequest forest_filter_plan(std::uintptr_t base) {
    auto plan = replace_call(base, "filter_generated_forest", forest_site, {0xe8, 0x20, 0xd3, 1, 0},
                             reinterpret_cast<std::uintptr_t>(forest_hook));
    plan.feature_id = "generated_forest_filter";
    return plan;
}

std::array<HookRequest, 3> edge_canal_guard_plans(std::uintptr_t base) {
    std::array plans{
        replace_call(base, "nile_delta_edge_canals", 0x296034, {0xe8,0x27,0x53,0xff,0xff},
                     reinterpret_cast<std::uintptr_t>(guard_edge_canals<0x296034>)),
        replace_call(base, "sea_power_edge_canals", 0x296611, {0xe8,0x4a,0x4d,0xff,0xff},
                     reinterpret_cast<std::uintptr_t>(guard_edge_canals<0x296611>)),
        replace_call(base, "east_meets_west_edge_canals", 0x296d0f, {0xe8,0x4c,0x46,0xff,0xff},
                     reinterpret_cast<std::uintptr_t>(guard_edge_canals<0x296d0f>)),
    };
    for (auto& plan : plans) plan.feature_id = "edge_canal_guard";
    return plans;
}

std::array<HookRequest, 2> large_world_resource_assignment_plans() {
    return {{
        {"regional_resource_assignment_comparison", 0x29137f, {0x8b,0x85,0x30,0xff,0xff,0xff,0x39,0x45,0xac},
         HookKind::guard, nullptr, nullptr, "large_world_resource_assignment"},
        {"regional_resource_assignment_branch", 0x291388, {0x0f,0x8c,0xae,0x01,0,0},
         HookKind::mid_hook, reinterpret_cast<void*>(bypass_large_world_start_assignment), nullptr,
         "large_world_resource_assignment"},
    }};
}

HookRequest hidden_tree_cleanup_plan(std::uintptr_t) {
    return {"remove_hidden_trees_before_region_rebuild", 0x28c77e, {0xe8, 0xdd, 0x38, 0xff, 0xff},
            HookKind::mid_hook, reinterpret_cast<void*>(before_regions), nullptr,
            "generated_hidden_tree_cleanup", "ronmodbase"};
}

std::array<HookRequest, 2> orphaned_forest_plans() {
    constexpr char id[] = "generated_orphaned_forest_cleanup";
    return {{
        {"observe_generated_world_block_writes", set_blocked_at, {0x55, 0x8b, 0xec, 0x83, 0xec, 0x10},
         HookKind::mid_hook, reinterpret_cast<void*>(observe_block), nullptr, id, "ronmodbase"},
        {"forest_block_producer", forest_block_call, {0xe8, 0xe7, 0x1c, 1, 0},
         HookKind::guard, nullptr, nullptr, id, "ronmodbase"},
    }};
}

void Dispatch::attach(std::uintptr_t base, const RONModBaseWorldGeneratorV1& generator,
                      ForestFilters forest_filters, std::uint32_t ground_rules, OilPolicies oil_policies) noexcept {
    image_ = base;
    generator_ = generator;
    forest_filters_ = std::move(forest_filters);
    oil_policies_ = std::move(oil_policies);
    ground_rules_ = ground_rules;
    installed.store(this, std::memory_order_release);
}

std::vector<HookRequest> Dispatch::plans(std::uintptr_t base) {
    const auto world = base + world_slot;
    std::vector<std::uint8_t> reset{0xe8, 0x13, 0xa6, 1, 0, 0xe8, 0x6e, 0x7a, 0xfe, 0xff, 0x8b, 0x35, 0, 0, 0, 0};
    write(reinterpret_cast<std::uintptr_t>(reset.data()), 12, world);
    std::vector<HookRequest> result{
        {"world_ground_invalidate_wipe", 0x2b2c00, {0x55, 0x8b, 0xec, 0x51, 0x53}, HookKind::mid_hook,
         reinterpret_cast<void*>(invalidate_ground<true>), nullptr, feature, "ronmodbase"},
        {"world_ground_invalidate_init", 0x2b76f0, {0x55, 0x8b, 0xec, 0x6a, 0xff}, HookKind::mid_hook,
         reinterpret_cast<void*>(invalidate_ground<false>), nullptr, feature, "ronmodbase"},
        {"world_generator_scope", 0x28bc90, {0x55, 0x8b, 0xec, 0x6a, 0xff}, HookKind::inline_hook,
         reinterpret_cast<void*>(make_map_hook), &original_map_, feature, "ronmodbase"},
        {"world_generator_cleared_world", 0x2985e8, std::move(reset),
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"new_world_generator_selection", generator_site, {0x53, 0x68, 0xfa, 0, 0, 0},
         HookKind::mid_hook, reinterpret_cast<void*>(generator_hook), nullptr, feature, "ronmodbase"},
        {"new_world_generator_cleanup", generator_tail, {0x33, 0xc0, 0xc7, 0x45, 0x94, 0, 0, 0, 0},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        replace_call(base, "world_generated_fertile_ground", fertile_site, {0xe8, 0xd3, 0xaf, 1, 0},
                     reinterpret_cast<std::uintptr_t>(terrain_hook<fertile_site, 0x2a6f90>)),
        replace_call(base, "world_restore_generated_ground", fix_site, {0xe8, 0x6a, 0xde, 1, 0},
                     reinterpret_cast<std::uintptr_t>(terrain_hook<fix_site, 0x2a9f70>)),
    };
    auto publication = world_layout::plans(base);
    result.insert(result.end(), std::make_move_iterator(publication.begin()), std::make_move_iterator(publication.end()));
    return result;
}

std::uintptr_t Dispatch::continuation() const noexcept { return image_ + generator_tail; }

void Dispatch::make_map(void* map, int players, int style, int mode) const {
    Ground ground{map, image_};
    const MapScope scope(ground);
    using Native = void(__thiscall*)(void*, int, int, int);
    reinterpret_cast<Native>(original_map_)(map, players, style, mode);
    ground.planned_regions = std::vector<std::uint8_t>{};
    ground.forest_filter = nullptr;
    ground.forest_blocks = std::vector<std::uint16_t>{};
    ground.forest_path_grid = 0;
    if (!scope.previous) completed_ground = std::move(ground);
}

bool Dispatch::try_generate(void* map, void* native_world, int players) const {
    if (!map || !native_world || !generation || generation->map != map || !generator_.generate ||
        generation->world || players < 1 || players > max_players)
        return false;
    const auto world = reinterpret_cast<std::uintptr_t>(native_world);
    if (read<std::uintptr_t>(image_, world_slot) != world) return false;

    const int width = read<int>(world);
    const int height = read<int>(world, 4);
    const auto tiles = read<std::uintptr_t>(world, 0x134);
    const auto cell_count = static_cast<std::int64_t>(width) * height;
    if (!tiles || width <= 0 || height <= 0 || cell_count != read<std::uint32_t>(world, 8) ||
        cell_count > std::numeric_limits<std::uint32_t>::max() / tile_stride)
        return false;
    const auto tileset = read<std::uintptr_t>(image_, tileset_slot);
    const auto name = terrain_blends::tileset_name(tileset);
    const int fertile_count = terrain_blends::subtype_count(tileset, 0);
    const auto rng = read<std::uintptr_t>(image_, rng_slot);
    if (!rng || name.empty() || !fertile_count || read<int>(tileset, 0x224) == 0 ||
        random_ranges::integer_mapping(image_) != command_framing::Padding::mixed_multiply_high)
        return false;

    const auto before = read<std::uint32_t>(rng);
    auto after = before;
    using Draw = int(__thiscall*)(std::uint32_t*, int, int);
    const auto draw = reinterpret_cast<Draw>(image_ + 0x639d70)(&after, 0, std::numeric_limits<int>::max());

    std::vector<std::uint8_t> regions;
    std::vector<std::uint8_t> textures;
    std::vector<std::uint16_t> forest_blocks;
    std::uintptr_t forest_path_grid{};
    std::array<RONModBaseWorldStartV1, max_players> starts{};
    try {
        regions.assign(static_cast<std::size_t>(cell_count), 0xff);
        textures.assign(static_cast<std::size_t>(cell_count), 0);
        const RONModBaseWorldGenerationContextV1 context{sizeof(context), static_cast<std::uint32_t>(width),
            static_cast<std::uint32_t>(height), static_cast<std::uint32_t>(players), static_cast<std::uint32_t>(draw),
            static_cast<std::uint32_t>(fertile_count), name.data(), static_cast<std::uint32_t>(name.size())};
        const RONModBaseWorldGenerationOutputV1 output{sizeof(output), static_cast<std::uint32_t>(cell_count),
            regions.data(), textures.data(), starts.data()};
        if (generator_.generate(generator_.user, &context, &output) != 1)
            return false;
        if (ground_rules_ & RONMODBASE_GENERATED_GROUND_CLEAR_ORPHANED_FOREST_BLOCKS) {
            forest_path_grid = path_grid(world, width, height).cells;
            if (forest_path_grid) forest_blocks.resize(static_cast<std::size_t>(cell_count));
        }
    } catch (...) {
        return false;
    }
    if (read<std::uint32_t>(rng) != before ||
        std::ranges::any_of(textures, [&](std::uint8_t subtype) { return subtype >= fertile_count; }))
        return false;

    std::array<world_layout::Position, max_players> positions{};
    for (int i = 0; i < players; ++i) positions[i] = {starts[i].x, starts[i].y};
    const world_layout::Layout layout{width, height, std::span{positions}.first(players), regions};
    if (!world_layout::publish(image_, map, native_world, layout)) return false;

    write(rng, 0, after);
    generation->world = world;
    generation->tileset = tileset;
    generation->tiles = tiles;
    generation->width = width;
    generation->height = height;
    generation->textures = std::move(textures);
    generation->checksum = checksum(generation->width, generation->height, fertile_count,
        std::as_bytes(std::span(name)), generation->textures);
    generation->forest_blocks = std::move(forest_blocks);
    generation->forest_path_grid = forest_path_grid;
    generation->starts = starts;
    generation->start_count = static_cast<std::uint32_t>(players);
    generation->fresh_mountains = cleans_mountains();
    if (const auto filter = forest_filters_.find(name); filter != forest_filters_.end()) {
        generation->planned_regions = std::move(regions);
        generation->forest_filter = &filter->second;
    }
    return true;
}

void Dispatch::apply_ground() const noexcept {
    const auto world = read<std::uintptr_t>(image_, world_slot);
    if (!generation || !current_ground(world)) return;
    for (std::size_t i = 0; i < generation->textures.size(); ++i) {
        const auto tile = generation->tiles + i * tile_stride;
        if (read<std::uint8_t>(tile, 2) == 0) write(tile, 3, generation->textures[i]);
    }
}

void Dispatch::filter_forest() const noexcept {
    const auto world = read<std::uintptr_t>(image_, world_slot);
    if (!generation || !current_ground(world) || !generation->forest_filter) return;
    const auto& mask = *generation->forest_filter;
    for (std::size_t cell = 0; cell < generation->planned_regions.size(); ++cell) {
        const auto subtype = generation->textures[cell];
        if (!generation->planned_regions[cell] || !(mask[subtype >> 3] & (1u << (subtype & 7)))) continue;
        const auto tile = generation->tiles + cell * tile_stride;
        write(tile, 0, static_cast<std::uint8_t>(read<std::uint8_t>(tile) & ~0x20));
    }
}

void Dispatch::observe_block_write(std::uintptr_t world, std::uintptr_t caller, int x, int y, bool blocked) const noexcept {
    if (!generation || generation->forest_blocks.empty() || !current_ground(world)) return;
    const auto grid = path_grid(world, generation->width, generation->height);
    if (grid.cells != generation->forest_path_grid || x < 0 || y < 0 || x >= grid.width || y >= grid.height) return;

    const auto tile = static_cast<std::size_t>(y / path_scale) * generation->width + x / path_scale;
    const auto bit = path_cell_bit(x, y);
    auto& recorded = generation->forest_blocks[tile];
    if (blocked && caller == image_ + forest_block_call + call_size) {
        if (!(read<std::uint16_t>(grid.cell(x, y)) & blocked_bit)) recorded |= bit;
    } else {
        recorded &= static_cast<std::uint16_t>(~bit);
    }
}

void Dispatch::remove_hidden_trees(bool after_transitions) const noexcept {
    if (!generation) return;
    const bool clear_trees = (ground_rules_ & RONMODBASE_GENERATED_GROUND_CLEAR_HIDDEN_TREES) != 0;
    const bool clear_orphans = after_transitions && !generation->forest_blocks.empty();
    if (!clear_trees && !clear_orphans) return;
    const auto world = read<std::uintptr_t>(image_, world_slot);
    const auto* ground = current_ground(world);
    if (!ground) return;
    const auto grid = path_grid(world, ground->width, ground->height);
    if (!grid.cells) return;

    constexpr std::uint16_t tree = 0x0030;
    const PreserveThreadState preserve;
    using SetCell = void(__thiscall*)(void*, int*, int*, int);
    const auto set_tree = reinterpret_cast<SetCell>(image_ + 0x2b2060);
    const auto set_blocked = reinterpret_cast<SetCell>(image_ + set_blocked_at);
    auto* native_world = reinterpret_cast<void*>(world);
    for (int tile_y = 0; tile_y < ground->height; ++tile_y) {
        for (int tile_x = 0; tile_x < ground->width; ++tile_x) {
            const auto index = static_cast<std::size_t>(tile_y) * ground->width + tile_x;
            const auto tile = ground->tiles + index * tile_stride;
            const auto flags = read<std::uint8_t>(tile);
            if (read<std::uint8_t>(tile, 2) != 0 || (flags & 0x20)) continue;
            const auto* orphans = clear_orphans && grid.cells == ground->forest_path_grid && !(flags & 0x78)
                ? &ground->forest_blocks[index] : nullptr;
            if (!clear_trees && (!orphans || !*orphans)) continue;

            for (int y = tile_y * path_scale; y < (tile_y + 1) * path_scale; ++y) {
                for (int x = tile_x * path_scale; x < (tile_x + 1) * path_scale; ++x) {
                    const auto cell = grid.cell(x, y);
                    auto state = read<std::uint16_t>(cell);
                    const bool marked_tree = (state & tree) == tree;
                    const bool orphan = !marked_tree && orphans && (*orphans & path_cell_bit(x, y));
                    if (!(clear_trees && marked_tree) && !orphan) continue;

                    auto cell_x = x, cell_y = y;
                    if (marked_tree) {
                        set_tree(native_world, &cell_x, &cell_y, 0);
                        state = read<std::uint16_t>(cell);
                    }
                    if ((state & blocked_bit) && !(state & structural_block))
                        set_blocked(native_world, &cell_x, &cell_y, 0);
                }
            }
        }
    }
}

HookRequest mountain_tree_cleanup_guard() {
    return {"guard native mountain tree removal", 0x2b2060, {0x55,0x8b,0xec,0x53,0x56,0x8b,0xd9},
        HookKind::guard, nullptr, nullptr, "generated_rock_tree_cleanup", "ronmodbase"};
}

bool finish_generated_mountains(std::uintptr_t base, const void* world) noexcept {
    const auto world_address = reinterpret_cast<std::uintptr_t>(world);
    if (generation || !completed_ground.fresh_mountains || base != completed_ground.image ||
        !current_ground(world_address)) return false;
    completed_ground.fresh_mountains = false;
    completed_ground.mountains_reported =
        repair_generated_mountain_ranges(base, world_address, completed_ground.textures, mountain_report);
    if (completed_ground.mountains_reported) mountain_report.world_serial = ++mountain_serial;
    return completed_ground.mountains_reported;
}

bool read_mountain_report(RONModBaseGeneratedMountainDiagnosticsV1& out) noexcept {
    if (generation || !completed_ground.mountains_reported || !current_ground(completed_ground.world)) return false;
    out = mountain_report;
    return true;
}

void Dispatch::distribute_oil() const noexcept {
    if (!generation || oil_policies_.empty()) return;
    const auto world = read<std::uintptr_t>(image_, world_slot);
    const auto* ground = current_ground(world);
    if (!ground) return;
    const auto policy = oil_policies_.find(terrain_blends::tileset_name(ground->tileset));
    if (policy == oil_policies_.end()) return;
    const auto grid = path_grid(world, ground->width, ground->height);
    if (!grid.cells) return;

    constexpr std::uint16_t oil_bit = 0x800;
    const PreserveThreadState preserve;
    std::vector<RONModBaseGeneratedOilChangeV1> changes;
    std::uint32_t used{};
    try {
        const auto count = static_cast<std::uint32_t>(ground->textures.size());
        std::vector<RONModBaseGeneratedOilCellV1> cells(count);
        for (std::uint32_t index = 0; index < count; ++index) {
            const auto tile = ground->tiles + static_cast<std::size_t>(index) * tile_stride;
            const auto flags = read<std::uint16_t>(tile);
            auto& cell = cells[index];
            cell.subtype = ground->textures[index];
            if (flags & oil_bit) cell.flags |= RONMODBASE_GENERATED_OIL_PRESENT;
            if (flags & 0x18) cell.flags |= RONMODBASE_GENERATED_OIL_ROCK_OR_MOUNTAIN;
            if (flags & 0x78) cell.flags |= RONMODBASE_GENERATED_OIL_ROUGH;
            if (read<std::uint8_t>(tile, 2) != 0) continue;
            cell.flags |= RONMODBASE_GENERATED_OIL_LAND;
            const auto x0 = static_cast<int>(index % ground->width) * path_scale;
            const auto y0 = static_cast<int>(index / ground->width) * path_scale;
            for (int dy = 0; dy < path_scale; ++dy)
                for (int dx = 0; dx < path_scale; ++dx)
                    if (read<std::uint16_t>(grid.cell(x0 + dx, y0 + dy)) & (blocked_bit | structural_block | 0x0200))
                        cell.flags |= RONMODBASE_GENERATED_OIL_BLOCKED;
        }
        const RONModBaseGeneratedOilContextV1 request{sizeof(request), static_cast<std::uint32_t>(ground->width),
            static_cast<std::uint32_t>(ground->height), count, cells.data(), ground->start_count, ground->starts.data()};
        changes.resize(count);
        const auto& rule = policy->second;
        used = rule.choose(rule.user, &request, changes.data(), count);
        if (!used || used > count || current_ground(world) != ground) return;

        constexpr std::uint8_t edited = 0x80;
        const auto edits = std::span{changes}.first(used);
        // Validate the entire ordered batch before publishing any change.
        for (const auto& change : edits) {
            if (change.cell >= count || change.present > 1) return;
            auto& flags = cells[change.cell].flags;
            const bool had_oil = (flags & RONMODBASE_GENERATED_OIL_PRESENT) != 0;
            if ((flags & edited) || !(flags & RONMODBASE_GENERATED_OIL_LAND) || had_oil == (change.present != 0) ||
                (change.present && (flags & RONMODBASE_GENERATED_OIL_BLOCKED))) return;
            flags |= edited;
        }
    } catch (...) {
        // Allocation or callback failure retains the native distribution.
        return;
    }
    using SetOil = void(__thiscall*)(void*, int*, int*, int);
    const auto set_oil = reinterpret_cast<SetOil>(image_ + 0x2b2a10);
    for (const auto& change : std::span{changes}.first(used)) {
        auto x = static_cast<int>(change.cell % ground->width);
        auto y = static_cast<int>(change.cell / ground->width);
        set_oil(reinterpret_cast<void*>(world), &x, &y, static_cast<int>(change.present));
    }
}

std::vector<std::uint8_t> save_ground(std::uintptr_t image) {
    const auto* ground = current_ground(read<std::uintptr_t>(image, world_slot));
    if (!ground || !ground->checksum) return {};
    const auto name = terrain_blends::tileset_name(ground->tileset);
    const auto variants = terrain_blends::subtype_count(ground->tileset, 0);
    const auto name_bytes = std::as_bytes(std::span(name));
    const auto size = sizeof(SnapshotHeader) + name_bytes.size() + ground->textures.size();
    if (size > ground_snapshot_limit || name.empty() || !variants)
        throw std::length_error("Generated ground exceeds its save bounds");

    const SnapshotHeader header{static_cast<std::uint32_t>(ground->width), static_cast<std::uint32_t>(ground->height),
        static_cast<std::uint32_t>(variants), static_cast<std::uint32_t>(name.size()), ground->checksum};
    std::vector<std::uint8_t> bytes(size);
    std::memcpy(bytes.data(), &header, sizeof(header));
    std::memcpy(bytes.data() + sizeof(header), name_bytes.data(), name_bytes.size());
    std::ranges::copy(ground->textures, bytes.begin() + sizeof(header) + name_bytes.size());
    return bytes;
}

std::optional<GroundCheckpoint> GroundCheckpoint::parse(std::span<const std::uint8_t> snapshot) {
    if (snapshot.size() < sizeof(SnapshotHeader) || snapshot.size() > ground_snapshot_limit) return std::nullopt;
    SnapshotHeader header{};
    std::memcpy(&header, snapshot.data(), sizeof(header));
    const auto body = snapshot.subspan(sizeof(header));
    const auto cells = static_cast<std::uint64_t>(header.width) * header.height;
    const auto name_size = static_cast<std::uint64_t>(header.name_length) * sizeof(wchar_t);
    if (!cells || !name_size || !header.variants || header.variants > 256 ||
        name_size > body.size() || cells != body.size() - name_size) return std::nullopt;
    const auto name = body.first(static_cast<std::size_t>(name_size));
    const auto textures = body.subspan(name.size());
    if (std::ranges::any_of(textures, [&](std::uint8_t texture) { return texture >= header.variants; }) ||
        checksum(static_cast<int>(header.width), static_cast<int>(header.height), static_cast<int>(header.variants),
            std::as_bytes(name), textures) != header.checksum) return std::nullopt;

    GroundCheckpoint checkpoint;
    checkpoint.width_ = static_cast<int>(header.width);
    checkpoint.height_ = static_cast<int>(header.height);
    checkpoint.variants_ = static_cast<int>(header.variants);
    checkpoint.checksum_ = header.checksum;
    checkpoint.name_.resize(header.name_length);
    std::memcpy(checkpoint.name_.data(), name.data(), name.size());
    checkpoint.textures_.assign(textures.begin(), textures.end());
    return checkpoint;
}

bool GroundCheckpoint::matches_world(std::uintptr_t image) const noexcept {
    if (!image || generation) return false;
    const auto world = read<std::uintptr_t>(image, world_slot);
    const auto tileset = read<std::uintptr_t>(image, tileset_slot);
    return world && tileset && read<std::uintptr_t>(world, 0x134) &&
        read<int>(world) == width_ && read<int>(world, 4) == height_ &&
        read<std::uint32_t>(world, 8) == textures_.size() &&
        terrain_blends::subtype_count(tileset, 0) == variants_ && terrain_blends::tileset_name(tileset) == name_;
}

bool GroundCheckpoint::restore(std::uintptr_t image) && noexcept {
    if (!matches_world(image)) return false;
    const auto world = read<std::uintptr_t>(image, world_slot);
    const auto tileset = read<std::uintptr_t>(image, tileset_slot);
    completed_ground = Ground{nullptr, image, world, tileset, read<std::uintptr_t>(world, 0x134),
        width_, height_, std::move(textures_), checksum_};
    return true;
}

std::uint32_t ground_checksum(std::uintptr_t image) noexcept {
    const auto* ground = current_ground(read<std::uintptr_t>(image, world_slot));
    return ground ? ground->checksum : 0;
}

void clear_ground() noexcept { completed_ground = {}; }

int planned_ground(std::uintptr_t world, int x, int y) noexcept {
    const auto* ground = current_ground(world);
    if (!ground || x < 0 || y < 0 || x >= ground->width || y >= ground->height) return -1;
    return ground->textures[static_cast<std::size_t>(y) * ground->width + x];
}

int planned_ground(std::uintptr_t world, int cell) noexcept {
    const auto* ground = current_ground(world);
    if (!ground || cell < 0 || static_cast<std::size_t>(cell) >= ground->textures.size()) return -1;
    return ground->textures[cell];
}

}
