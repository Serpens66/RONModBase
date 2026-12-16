#include "game/ee2024/object_capacity.hpp"
#include "game/ee2024/replay_playback.hpp"
#include "core/platform.hpp"
#include "hooks/preserve_thread_state.hpp"
#include "hooks/simulation_state.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <utility>

namespace rf::object_capacity {
namespace {
enum class Value : std::uint8_t {
    units, negative_units, last_unit, negative_last_unit, after_units, total, last_object,
    units_bytes, after_units_bytes, total_bytes, negative_double_unit_boundary, last_building_offset
};

struct Site {
    std::uint32_t rva;
    std::uint8_t offset;
    std::uint8_t length;
    Value value;
    std::array<std::uint8_t, 11> original;
};

constexpr std::uintptr_t objects_global = 0x80618c;
constexpr std::uintptr_t game_global = 0x8061ec;
constexpr std::uintptr_t starts_global = 0x806198;
constexpr std::uintptr_t ends_global = 0x806190;
constexpr std::uintptr_t starts_rva = 0x8ab2fc;
constexpr std::uintptr_t ends_rva = 0x8ab2f0;
constexpr std::uintptr_t malloc_import = 0x6c54f0;
constexpr std::uintptr_t free_import = 0x6c5500;
constexpr std::uintptr_t list_vtable = 0x7437e4;
constexpr std::uintptr_t unit_lists_rva = 0x80aeb0;
constexpr std::uintptr_t unit_list_vtable = 0x741d00;
constexpr std::uintptr_t leaders_rva = 0xa3a390;
constexpr std::size_t native_list_stride = 0x1c;
constexpr std::size_t native_total = 0x6c0;
constexpr std::size_t unit_mark = 0x15c;
constexpr std::size_t building_mark = 0x184;
constexpr std::size_t wall_mark = 0x1ac;
constexpr unsigned neutral_unsaved = 9;
constexpr unsigned neutral_mask = 0x300u;
constexpr unsigned all_lists_mask = 0x3ffu;
constexpr int maximum_capacity = 32768;
constexpr unsigned scenario_export_rva = 0x5af2c0;
constexpr int scenario_export_error = 1;
constexpr unsigned native_objects_init = 0x25ea80;
constexpr unsigned with_splash = 0x18e064;
constexpr unsigned without_splash = 0x18e25b;
constexpr char operand_feature[] = "object_capacity_operands";
constexpr char initialization_feature[] = "object_capacity_init";
FreshInitialization* fresh_initialization{};
thread_local const void* scoped_game{};
thread_local bool scoped_fresh{};
thread_local bool scoped_allows_expansion{};
thread_local LoadTransition* load_transition{};
constexpr unsigned pause_loaded_game = 0x1a295d;
// Keep the prefix's network and asset pumps before the instruction-layout transition.
constexpr unsigned loaded_game_data = 0x1a2c7d;
constexpr unsigned game_playing = 0x558;
constexpr unsigned game_loading = 0x55c;
constexpr unsigned saved_object_list = 0x254284;
constexpr unsigned saved_object_list_return = 0x25428d;
constexpr unsigned objects_walker_return = 0x2543ac;
constexpr unsigned native_table_allocation = 0x5d7b5;
constexpr unsigned native_object_result = 0x5d853;
constexpr unsigned native_object_payload = 0x5d8ba;
constexpr unsigned native_object_path_result = 0x2478bf;
constexpr unsigned native_path_array_caller = 0x24791e;
constexpr unsigned native_path_array_start = 0x73143;
constexpr unsigned native_path_array_return = 0x732dd;
constexpr unsigned native_payload_next_object = 0x5d8c3;
constexpr unsigned queue_pool_counts = 0xacd9d0;
constexpr unsigned queue_node_recycler = 0x88d9c0;
constexpr unsigned internal_strings_slot = 0x806378;
constexpr std::size_t native_object_path_size = 0x20;
constexpr unsigned native_list_walker_return = 0x5d8c8;
constexpr unsigned native_factory_error_branch = 0x245219;
constexpr unsigned native_factory_return = 0x2452c0;
constexpr unsigned loaded_object_data = 0x1a2c83;
constexpr unsigned walker_cleanup = 0x1a356a;
constexpr unsigned after_walker = 0x1a6e9b;
constexpr unsigned native_load_return = 0x1a6f96;
constexpr int native_load_failure = 6;
constexpr char load_feature[] = "object_capacity_load";

void before_saved_objects(safetyhook::Context& context) noexcept {
    if (load_transition) load_transition->enter_objects(context);
}
void before_saved_object_list(safetyhook::Context& context) noexcept {
    if (load_transition) load_transition->check_object_list(context);
}

void after_saved_object_list(safetyhook::Context& context) noexcept {
    if (load_transition) load_transition->finish_object_list(context);
}

void after_saved_table_allocation(safetyhook::Context& context) noexcept {
    if (load_transition) load_transition->check_table_allocation(context);
}

void saved_object_factory_error(safetyhook::Context& context) noexcept {
    if (load_transition) load_transition->return_failed_object_allocation(context);
}

void after_saved_object_allocation(safetyhook::Context& context) noexcept {
    if (load_transition) load_transition->check_object_allocation(context);
}

void before_saved_object_payload(safetyhook::Context& context) noexcept {
    if (load_transition) load_transition->prepare_object_payload(context);
}

void before_saved_unit_registration(safetyhook::Context& context) noexcept {
    if (load_transition) load_transition->prepare_unit_registration(context);
}
void after_saved_subobject(safetyhook::Context& context) noexcept {
    if (load_transition) load_transition->finish_subobject(context);
}

void after_saved_object_path_allocation(safetyhook::Context& context) noexcept {
    if (load_transition) load_transition->provide_object_path(context);
}

void before_saved_unit_movement(safetyhook::Context& context) noexcept {
    if (load_transition) load_transition->read_unit_movement(context);
}

void before_saved_unit_orders(safetyhook::Context& context) noexcept {
    if (load_transition) load_transition->read_unit_orders(context);
}

void before_saved_unit_figures(safetyhook::Context& context) noexcept {
    if (load_transition) load_transition->load_unit_figures(context);
}

void before_saved_building_queue(safetyhook::Context& context) noexcept {
    if (load_transition) load_transition->read_building_queue(context);
}

void after_saved_building_queue(safetyhook::Context& context) noexcept {
    if (load_transition) load_transition->finish_building_queue(context);
}

void after_queue_allocation(safetyhook::Context& context) noexcept {
    if (load_transition) load_transition->check_queue_allocation(context);
}

void before_saved_path_array(safetyhook::Context& context) noexcept {
    if (load_transition) load_transition->read_object_path_array(context);
}

template<unsigned Exit, bool LoaderInEbx = false>
void after_saved_path_reader(safetyhook::Context& context) noexcept {
    if (load_transition) load_transition->unwind_object_path(context, LoaderInEbx ? context.ebx : context.edi, Exit);
}

void after_saved_object_payload(safetyhook::Context& context) noexcept {
    if (load_transition) load_transition->finish_object_payload(context);
}

void before_units_rebuild(safetyhook::Context& context) noexcept {
    if (load_transition) load_transition->publish_objects(context);
}
void after_save_walker(safetyhook::Context& context) noexcept {
    if (SimulationStateDispatch::reject_saved_world(context)) return;
    if (load_transition) load_transition->return_failure(context);
}
std::uintptr_t scenario_export_image{};
void* original_scenario_export{};

template<class T>
T read(const void* ptr, std::size_t offset = 0) noexcept {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(ptr) + offset, sizeof(value));
    return value;
}

template<class T>
T image_read(std::uintptr_t base, std::size_t rva) noexcept {
    return read<T>(reinterpret_cast<const void*>(base + rva));
}

template<class T>
void write(void* ptr, std::size_t offset, const T& value) noexcept {
    std::memcpy(static_cast<std::byte*>(ptr) + offset, &value, sizeof(value));
}

bool native_callbacks_ready(std::uintptr_t base) noexcept {
    const PreserveThreadState preserve;
    // NetDaemon may invoke this erased functor across a native loading pump.
    // Refuse a nonempty callback even before suspending is set; never downgrade one peer's layout.
    const auto* menu = image_read<const std::byte*>(base, 0xa3a16c);
    if (!menu) return true;
    const void* callback{};
    SIZE_T transferred{};
    return ReadProcessMemory(GetCurrentProcess(), menu + 0x12cc, &callback, sizeof(callback), &transferred) &&
        transferred == sizeof(callback) && !callback;
}

bool stock_scenario_layout(std::uintptr_t base) noexcept {
    constexpr Layout stock;
    const auto* game = image_read<const std::byte*>(base, game_global);
    if (read_live_layout(base, game) != stock) return false;
    const auto* objects = image_read<const std::byte*>(base, objects_global);
    for (unsigned owner = 0; owner < 8; ++owner) {
        if (!(image_read<std::uint8_t>(base, leaders_rva + owner * 0x6eec) & 1)) continue;
        const auto offset = owner * sizeof(int);
        const auto unit = read<int>(objects, unit_mark + offset);
        const auto building = read<int>(objects, building_mark + offset);
        const auto wall = read<int>(objects, wall_mark + offset);
        if (unit < 0 || unit > stock.units || building < 0 || building > stock.total() ||
            (wall != 0 && wall != stock.total())) return false;
    }
    return true;
}

int export_stock_scenario(void* writer, const void* path, const void* context, void* chunks) {
    {
        const PreserveThreadState preserve;
        if (!stock_scenario_layout(scenario_export_image)) {
            runtime_event("Scenario export declined: the current object layout exceeds or differs from the native scenario format");
            return scenario_export_error;
        }
    }
    using Export = int (__thiscall *)(void*, const void*, const void*, void*);
    return reinterpret_cast<Export>(original_scenario_export)(writer, path, context, chunks);
}

int __fastcall export_scenario(void* writer, void*, const void* path, const void* context, void* chunks) {
    if (auto* capacity = FreshInitialization::for_image(scenario_export_image))
        return capacity->export_scenario_with_stock_layout(writer, path, context, chunks);
    return export_stock_scenario(writer, path, context, chunks);
}

int __fastcall initialize_objects(void* objects, void*) noexcept {
    return fresh_initialization ? fresh_initialization->initialize(objects) : 1;
}

HookRequest redirect_init(std::uintptr_t base, unsigned site, std::vector<std::uint8_t> expected) {
    std::vector<std::uint8_t> call{0xe8,0,0,0,0};
    const auto relative = reinterpret_cast<std::uintptr_t>(initialize_objects) - (base + site + call.size());
    write(call.data(), 1, relative);
    return {"object capacity initialize lists", site, std::move(expected), HookKind::bytes, nullptr, nullptr,
        initialization_feature, "ronmodbase", std::move(call)};
}

constexpr std::uint32_t legacy_save_version = 15;
constexpr std::uint32_t current_save_version = 16;

std::uint32_t word(const std::uint8_t* bytes) noexcept {
    return bytes[0] | (std::uint32_t(bytes[1]) << 8) | (std::uint32_t(bytes[2]) << 16) | (std::uint32_t(bytes[3]) << 24);
}

bool skip_save_string(SavePrefixReader reader, std::wstring* output = nullptr) {
    std::array<std::uint8_t, 4> count{};
    if (!reader.read(reader.context, count)) return false;
    const auto characters = word(count.data());
    if (characters > 65535) return false;
    if (!output) return reader.skip(reader.context,2 * characters);
    output->resize(characters);
    return reader.read(reader.context,{reinterpret_cast<std::uint8_t*>(output->data()),2 * characters}) &&
        output->find(L'\0') == output->npos;
}

bool skip_game_info(std::uint32_t version, SavePrefixReader reader, replay_header::Selection* selection = nullptr) {
    const auto skip = [&](std::size_t bytes) { return reader.skip(reader.context, bytes); };
    if (!skip(1) || !skip_save_string(reader) || !skip(54)) return false;

    std::array<std::uint8_t, 3> player_prefix{};
    for (unsigned player = 0; player != 8; ++player) {
        if (!reader.read(reader.context, player_prefix)) return false;
        if ((player_prefix[1] & 1) && (!skip(57) || !skip_save_string(reader))) return false;
    }
    const auto workshop = version == current_save_version;
    const auto id = [&](replay_header::PackageSelection* package) {
        if (!workshop) return true;
        if (!package) return skip(8);
        return reader.read(reader.context,{reinterpret_cast<std::uint8_t*>(&package->id),sizeof(package->id)});
    };
    if (!id(selection ? &selection->scenario : nullptr) ||
        !skip_save_string(reader,selection ? &selection->scenario_script : nullptr) ||
        !skip_save_string(reader,selection ? &selection->scenario_path : nullptr) ||
        !skip_save_string(reader,selection ? &selection->scenario.directory : nullptr) ||
        !id(selection ? &selection->game : nullptr) ||
        !skip_save_string(reader,selection ? &selection->game.directory : nullptr)) return false;
    return true;
}

constexpr Site sites[]{
#include "game/ee2024/object_capacity_sites.inc"
};

constexpr std::int32_t operand(Value value, Layout layout) noexcept {
    const auto units = layout.units;
    const auto total = layout.total();
    switch (value) {
    case Value::units: return units;
    case Value::negative_units: return -units;
    case Value::last_unit: return units - 1;
    case Value::negative_last_unit: return 1 - units;
    case Value::after_units: return units + 1;
    case Value::total: return total;
    case Value::last_object: return total - 1;
    case Value::units_bytes: return 4 * units;
    case Value::after_units_bytes: return 4 * (units + 1);
    case Value::total_bytes: return 4 * total;
    case Value::negative_double_unit_boundary: return 1 - 2 * units;
    case Value::last_building_offset: return layout.buildings - 1;
    }
    return 0;
}

constexpr std::uint8_t byte_of(std::int32_t value, unsigned index) noexcept {
    return static_cast<std::uint8_t>(static_cast<std::uint32_t>(value) >> (8 * index));
}

constexpr bool valid_inventory() noexcept {
    std::uint32_t previous_end{};
    for (const auto& site : sites) {
        if (site.rva < previous_end || !site.offset || site.offset + 4 > site.length ||
            site.length > site.original.size()) return false;
        const auto stock = operand(site.value, {});
        for (unsigned i = 0; i < 4; ++i)
            if (site.original[site.offset + i] != byte_of(stock, i)) return false;
        previous_end = site.rva + site.length;
    }
    return true;
}
// The 203 z38 operands plus the BHS building validator's building-count operand.
static_assert(std::size(sites) == 204 && valid_inventory());

std::vector<std::uint8_t> instruction(const Site& site, Layout layout) {
    std::vector<std::uint8_t> bytes(site.original.begin(), site.original.begin() + site.length);
    const auto value = operand(site.value, layout);
    for (unsigned i = 0; i < 4; ++i) bytes[site.offset + i] = byte_of(value, i);
    return bytes;
}
}

std::optional<Layout> read_live_layout(std::uintptr_t base, const void* game) noexcept {
    if (!base || !game || image_read<const void*>(base, game_global) != game) return std::nullopt;
    const auto* starts = image_read<const int*>(base, starts_global);
    const auto* ends = image_read<const int*>(base, ends_global);
    const auto* objects = image_read<const std::byte*>(base, objects_global);
    if (!objects || read<int>(objects, 0x1f4) != 1 ||
        starts != reinterpret_cast<const int*>(base + starts_rva) ||
        ends != reinterpret_cast<const int*>(base + ends_rva)) return std::nullopt;

    const auto units = starts[1];
    const auto total = starts[2];
    if (units < 2000 || units > 31000 || total < units + 1000 || total > 32000 || starts[0] != 0 ||
        ends[0] != units || ends[1] != total || ends[2] != total || read<int>(game, native_total) != total)
        return std::nullopt;

    // A changed table is observable only once the shared allocator operands agree with it.
    constexpr auto push_immediate = 0x68;
    if (image_read<std::uint8_t>(base, 0x25e12d) != push_immediate || image_read<int>(base, 0x25e12e) != units ||
        image_read<std::uint8_t>(base, 0x25d1a3) != push_immediate || image_read<int>(base, 0x25d1a4) != total ||
        image_read<std::uint8_t>(base, 0x25d1a8) != push_immediate || image_read<int>(base, 0x25d1a9) != units)
        return std::nullopt;
    return Layout{units, total - units};
}

std::vector<HookRequest> operand_plan(Layout from, Layout to) {
    if (!from.valid() || !to.valid()) throw std::invalid_argument("Invalid object capacity layout");
    std::vector<HookRequest> plan;
    plan.reserve(std::size(sites));
    for (const auto& site : sites)
        plan.push_back({"object capacity operand", site.rva, instruction(site, from), HookKind::bytes, nullptr, nullptr,
                        operand_feature, "ronmodbase", instruction(site, to)});
    return plan;
}

SaveLayoutProbe read_save_layout(std::uint32_t version, SavePrefixReader reader) noexcept try {
    if (version != legacy_save_version && version != current_save_version)
        return {SaveLayoutStatus::unsupported_version};
    if (!reader.read || !reader.skip) return {};

    constexpr unsigned console_bytes = 32 + 10 + 116;
    std::array<replay_header::Selection,2> selections;
    if (!skip_game_info(version, reader, &selections[0]) || !reader.skip(reader.context, console_bytes)) return {};
    std::array<std::uint8_t, 24> ranges{};
    if (!reader.read(reader.context, ranges)) return {};

    const auto units = word(ranges.data() + 4);
    const auto total = word(ranges.data() + 8);
    if (word(ranges.data()) != 0 || units < 2000 || units > 31000 || total < units + 1000 || total > 32000 ||
        word(ranges.data() + 12) != units || word(ranges.data() + 16) != total || word(ranges.data() + 20) != total)
        return {};

    // Game::walk_data starts with another section marker and an independently serialized GameInfo.
    constexpr auto num_objects_offset = native_total - 0x550;
    std::array<std::uint8_t, 4> count{};
    if (!reader.skip(reader.context, 1) || !skip_game_info(version, reader, &selections[1]) ||
        !reader.skip(reader.context, num_objects_offset) || !reader.read(reader.context, count)) return {};
    const auto declared = word(count.data());
    const Layout layout{static_cast<int>(units), static_cast<int>(total - units)};
    if (declared != total) return {SaveLayoutStatus::inconsistent_total, layout, declared};
    if (layout != Layout{}) {
        // Admit the same modes as fresh expansion before any native prefix callbacks can run.
        constexpr auto game_block_end = 0x6e4;
        std::array<std::uint8_t, 8> mask_header{};
        std::array<std::uint8_t, 32> flags{};
        if (!reader.skip(reader.context, game_block_end - native_total - sizeof(std::uint32_t)) ||
            !reader.read(reader.context, mask_header) || word(mask_header.data()) != 256 ||
            word(mask_header.data() + 4) != flags.size() || !reader.read(reader.context, flags)) return {};
        if ((flags[1] & 0x5a) || (flags[2] & 0x0a))
            return {SaveLayoutStatus::unsupported_mode, layout, declared};
    }
    return {SaveLayoutStatus::ready, layout, declared, std::move(selections),version == legacy_save_version};
} catch (...) { return {}; }

HookRequest scenario_export_plan(std::uintptr_t base) {
    scenario_export_image = base;
    return {"scenario export object layout", scenario_export_rva, {0x55,0x8b,0xec,0x6a,0xff},
        HookKind::inline_hook, reinterpret_cast<void*>(export_scenario), &original_scenario_export,
        "stock_scenario_export", "ronmodbase"};
}

WorldInitScope::WorldInitScope(const void* game, bool fresh, bool allows_expansion) noexcept
    : previous_game_(scoped_game), previous_fresh_(scoped_fresh),
      previous_allows_expansion_(scoped_allows_expansion) {
    scoped_game = game;
    scoped_fresh = fresh;
    scoped_allows_expansion = allows_expansion;
}

WorldInitScope::~WorldInitScope() {
    scoped_game = previous_game_;
    scoped_fresh = previous_fresh_;
    scoped_allows_expansion = previous_allows_expansion_;
}

FreshInitialization::~FreshInitialization() {
    if (fresh_initialization == this) fresh_initialization = nullptr;
}

std::vector<HookRequest> FreshInitialization::plans(std::uintptr_t base, bool include_shared_load_result) {
    auto plan = operand_plan({}, {});
    plan.push_back(redirect_init(base, with_splash, {0xe8,0x17,0x0a,0x0d,0}));
    plan.push_back(redirect_init(base, without_splash, {0xe8,0x20,0x08,0x0d,0}));
    plan.push_back({"object capacity splash error check", with_splash + 5, {0x85,0xc0,0x0f,0x85,0x2d,1,0,0},
        HookKind::guard, nullptr, nullptr, initialization_feature, "ronmodbase", {}, true});
    plan.push_back({"object capacity no-splash error check", without_splash + 5, {0x85,0xc0,0x0f,0x85,0x36,0xff,0xff,0xff},
        HookKind::guard, nullptr, nullptr, initialization_feature, "ronmodbase", {}, true});
    plan.push_back({"object capacity native init entry", native_objects_init, {0x55,0x8b,0xec,0x6a,0xff},
        HookKind::guard, nullptr, nullptr, initialization_feature, "ronmodbase", {}, true});
    auto load = LoadTransition::plans(base, include_shared_load_result);
    std::ranges::move(load, std::back_inserter(plan));
    auto integrity = SimulationStateDispatch::save_stream_integrity_plans();
    std::ranges::move(integrity, std::back_inserter(plan));
    return plan;
}

FreshInitialization* FreshInitialization::for_image(std::uintptr_t base) noexcept {
    return fresh_initialization && fresh_initialization->base_ == base ? fresh_initialization : nullptr;
}

bool FreshInitialization::attach(std::uintptr_t base, HookManager& manager, std::string_view module,
                                 Layout configured) noexcept {
    if (!base || module.empty() || !configured.valid() || fresh_initialization || !manager.has_group(module)) return false;
    base_ = base;
    manager_ = &manager;
    module_ = module;
    configured_ = configured;
    published_game_ = image_read<const void*>(base, game_global);
    fresh_initialization = this;
    return true;
}

bool FreshInitialization::prepare_layout(Layout target) {
    const auto next = operand_plan(active_, target);
    if (target == Layout{} && active_ == target)
        return manager_->rewrite_byte_group(module_, operand_feature, next);

    const auto previous = operand_plan(target, active_);
    ListStorage lists;
    if (!lists.prepare_fresh(base_, target) || !manager_->rewrite_byte_group(module_, operand_feature, next)) return false;
    if (!lists.commit()) {
        // A failed commit leaves all native descriptors intact. Restore the matching instruction layout.
        try {
            if (manager_->rewrite_byte_group(module_, operand_feature, previous)) return false;
        } catch (...) {}
        std::terminate();
    }
    active_ = target;
    return true;
}

std::optional<Layout> FreshInitialization::active_layout() const noexcept {
    const std::unique_lock mutation{mutation_gate_, std::try_to_lock};
    if (!mutation.owns_lock() || !published_game_ || published_game_ != image_read<const void*>(base_, game_global))
        return std::nullopt;
    return active_;
}

std::optional<Layout> FreshInitialization::live_layout(const void* game) const noexcept {
    const std::unique_lock access{mutation_gate_, std::try_to_lock};
    if (!access.owns_lock() || !game || published_game_ != game) return std::nullopt;
    return read_live_layout(base_, game);
}

bool FreshInitialization::matches_active_layout(const void* game) const noexcept {
    const std::unique_lock access{mutation_gate_, std::try_to_lock};
    return access.owns_lock() && game && published_game_ == game && read_live_layout(base_, game) == active_;
}

int FreshInitialization::export_scenario_with_stock_layout(void* writer, const void* path, const void* context,
                                                            void* chunks) {
    const std::unique_lock access{mutation_gate_, std::try_to_lock};
    // The scenario writer reads the same layout after the initial guard and can dispatch native callbacks.
    if (!access.owns_lock() || !published_game_ || published_game_ != image_read<const void*>(base_, game_global) ||
        active_ != Layout{}) return scenario_export_error;
    return export_stock_scenario(writer, path, context, chunks);
}

int FreshInitialization::initialize(void* objects) noexcept {
    if (!manager_) return 1;
    const std::unique_lock mutation{mutation_gate_, std::try_to_lock};
    if (!mutation.owns_lock()) return 1;
    const auto* game = image_read<const std::byte*>(base_, game_global);
    const auto scoped = game && game == scoped_game;
    if (!scoped && active_ != Layout{}) return 1;
    published_game_ = nullptr;

    if (scoped) {
        const PreserveThreadState preserve;
        const auto eligible = scoped_fresh && scoped_allows_expansion && !(read<std::uint8_t>(game, 0x821) & 0x5a) &&
            !(read<std::uint8_t>(game, 0x822) & 0x0a);
        const bool playback = (read<std::uint8_t>(game, 0x820) & 0x10) != 0;
        const auto archived = scoped_fresh && playback ? replay_playback::object_layout_for_world(base_, game) : std::nullopt;
        if (archived && !eligible) return 1;
        const auto target = playback ? archived.value_or(Layout{}) : configured_;
        const auto admitted = eligible ? target : Layout{};
        if ((admitted != Layout{} || active_ != Layout{}) && !native_callbacks_ready(base_)) {
            runtime_event("Object capacity initialization declined: configured native suspend callback");
            return 1;
        }
        bool prepared{};
        try { prepared = prepare_layout(admitted); }
        catch (...) {}
        if (!prepared) {
            runtime_event("Object capacity initialization declined: could not prepare the requested layout");
            return 1;
        }
    }

    using Init = int (__thiscall *)(void*);
    const auto result = reinterpret_cast<Init>(base_ + native_objects_init)(objects);
    if (!scoped && result == 0 && read_live_layout(base_, game) == active_) published_game_ = game;
    return result;
}

void FreshInitialization::finish_fresh_initialization(const void* game, bool succeeded) noexcept {
    const std::unique_lock mutation{mutation_gate_, std::try_to_lock};
    if (!mutation.owns_lock() || game != image_read<const void*>(base_, game_global)) return;
    published_game_ = succeeded && read_live_layout(base_, game) == active_ ? game : nullptr;
}

ListStorage::~ListStorage() { cancel(); }

void ListStorage::cancel() noexcept {
    for (auto*& table : owned_buffers_) {
        if (table) release_(table);
        table = nullptr;
    }
    base_ = 0;
}

ListStorage::List ListStorage::snapshot(unsigned owner) const noexcept {
    const auto offset = owner * native_list_stride;
    return {read<void**>(objects_, 0x14 + offset), read<int>(objects_, 8 + offset), read<int>(objects_, 0xc + offset),
        read<int>(objects_, unit_mark + owner * sizeof(int)),
        read<int>(objects_, building_mark + owner * sizeof(int)),
        read<int>(objects_, wall_mark + owner * sizeof(int))};
}

unsigned ListStorage::selected_lists() const noexcept {
    if (loaded_) {
        unsigned mask{};
        for (unsigned owner = 0; owner < prior_.size(); ++owner)
            if (prior_[owner].table) mask |= 1u << owner;
        return mask;
    }
    if ((read<std::uint8_t>(game_, 0x821) & 0x18) || (read<std::uint8_t>(game_, 0x822) & 2)) return all_lists_mask;
    unsigned mask = neutral_mask;
    for (unsigned owner = 0; owner < 8; ++owner)
        if (image_read<std::uint8_t>(base_, leaders_rva + owner * 0x6eec) & 1) mask |= 1u << owner;
    return mask;
}

bool ListStorage::saved_ranges_match() const noexcept {
    return starts_ == reinterpret_cast<int*>(base_ + starts_rva) && ends_ == reinterpret_cast<int*>(base_ + ends_rva) &&
        starts_[0] == 0 && starts_[1] == saved_.units && starts_[2] == saved_.total() &&
        ends_[0] == saved_.units && ends_[1] == saved_.total() && ends_[2] == saved_.total() &&
        read<int>(game_, native_total) == saved_.total();
}

bool ListStorage::admissible(unsigned owner, const List& list) const noexcept {
    if (read<std::uintptr_t>(objects_, 4 + owner * native_list_stride) != base_ + list_vtable ||
        list.length < 0 || list.length > list.capacity || list.capacity > maximum_capacity ||
        (list.capacity > 0) != (list.table != nullptr)) return false;
    if (!loaded_ || owner == neutral_unsaved) {
        if (!loaded_ && !(selected_ & (1u << owner))) return true;
        if (!loaded_ && (list.unit_mark || list.building_mark || list.wall_mark)) return false;
        if (!list.table) return true;
        return std::all_of(list.table, list.table + list.length, [](const void* item) { return !item; });
    }

    if (list.unit_mark < 0 || list.unit_mark > saved_.units || list.unit_mark > list.length ||
        (list.building_mark && (list.building_mark < saved_.units || list.building_mark > saved_.total())) ||
        (list.building_mark > saved_.units && list.building_mark > list.length) ||
        (list.wall_mark != 0 && list.wall_mark != saved_.total())) return false;
    if (!list.table || list.length <= saved_.total()) return true;
    return std::all_of(list.table + saved_.total(), list.table + list.length, [](const void* item) { return !item; });
}

bool ListStorage::prepare_fresh(std::uintptr_t base, Layout target) noexcept {
    return prepare(base, {}, target, false);
}

bool ListStorage::prepare_loaded(std::uintptr_t base, Layout saved, Layout target) noexcept {
    return prepare(base, saved, target, true);
}

bool ListStorage::prepare(std::uintptr_t base, Layout saved, Layout target, bool loaded,
                          std::array<void**, 10>* reserved) noexcept {
    if (base_ || !base || !target.valid() ||
        (loaded && (!saved.valid() || saved.units != target.units || target.buildings < saved.buildings))) return false;
    objects_ = image_read<std::byte*>(base, objects_global);
    game_ = image_read<std::byte*>(base, game_global);
    allocate_ = image_read<Allocate>(base, malloc_import);
    release_ = image_read<Release>(base, free_import);
    if (!objects_ || !game_ || !allocate_ || !release_ || read<int>(objects_, 0x1f4) != static_cast<int>(loaded))
        return false;

    base_ = base;
    loaded_ = loaded;
    saved_ = saved;
    target_ = target;
    starts_ = image_read<int*>(base, starts_global);
    ends_ = image_read<int*>(base, ends_global);
    if (loaded && !saved_ranges_match()) { cancel(); return false; }
    for (unsigned owner = 0; owner < prior_.size(); ++owner) prior_[owner] = snapshot(owner);
    selected_ = selected_lists();
    for (unsigned owner = 0; owner < prior_.size(); ++owner) {
        const auto& list = prior_[owner];
        const auto duplicate_owner = [&](const List& other) { return other.table == list.table; };
        if (!admissible(owner, list) ||
            (list.table && std::any_of(prior_.begin(), prior_.begin() + owner, duplicate_owner))) {
            cancel();
            return false;
        }
    }

    for (unsigned owner = 0; owner < prior_.size(); ++owner) {
        if (!(selected_ & (1u << owner)) || prior_[owner].capacity >= target.total()) continue;
        owned_buffers_[owner] = reserved ? std::exchange((*reserved)[owner], nullptr)
                                       : static_cast<void**>(allocate_(target.total() * sizeof(void*)));
        if (!owned_buffers_[owner]) { cancel(); return false; }
    }
    return true;
}

bool ListStorage::unchanged() const noexcept {
    if (!base_ || image_read<std::byte*>(base_, objects_global) != objects_ ||
        image_read<std::byte*>(base_, game_global) != game_ ||
        image_read<Allocate>(base_, malloc_import) != allocate_ || image_read<Release>(base_, free_import) != release_ ||
        read<int>(objects_, 0x1f4) != static_cast<int>(loaded_) || selected_lists() != selected_) return false;
    if (loaded_ && (image_read<int*>(base_, starts_global) != starts_ || image_read<int*>(base_, ends_global) != ends_ ||
                    !saved_ranges_match())) return false;
    for (unsigned owner = 0; owner < prior_.size(); ++owner)
        if (snapshot(owner) != prior_[owner] || !admissible(owner, prior_[owner])) return false;
    return true;
}

bool ListStorage::commit() noexcept {
    const auto published = publish_descriptors();
    cancel();
    return published;
}

bool ListStorage::publish_descriptors() noexcept {
    if (!unchanged()) return false;
    const auto target = target_.total();
    for (unsigned owner = 0; owner < prior_.size(); ++owner) {
        const auto& list = prior_[owner];
        const auto offset = owner * native_list_stride;
        auto*& replacement = owned_buffers_[owner];
        if (replacement) {
            if (list.length) std::copy_n(list.table, list.length, replacement);
            std::fill(replacement + list.length, replacement + target, nullptr);
            write(objects_, 0x14 + offset, replacement);
            write(objects_, 0xc + offset, target);
            replacement = list.table;
        } else if (loaded_ && list.table && list.length < target) {
            std::fill(list.table + list.length, list.table + target, nullptr);
        }
        if (loaded_ && list.table && list.length < target) write(objects_, 8 + offset, target);
    }
    if (loaded_) {
        starts_[2] = ends_[1] = ends_[2] = target;
        write(game_, native_total, target);
        write(objects_, unit_mark + neutral_unsaved * sizeof(int), 0);
        write(objects_, building_mark + neutral_unsaved * sizeof(int), target_.units);
        for (unsigned owner = 0; owner < prior_.size(); ++owner)
            write(objects_, wall_mark + owner * sizeof(int), target);
    }
    base_ = 0;
    return true;
}

LoadStorage::~LoadStorage() { cancel(); }

void LoadStorage::cancel() noexcept {
    if (path_reserve_) release_(std::exchange(path_reserve_, nullptr));
    for (auto* buffers : {&object_buffers_, &unit_buffers_}) {
        for (auto*& table : *buffers) {
            if (table) release_(table);
            table = nullptr;
        }
    }
    base_ = 0;
}

bool LoadStorage::reserve(std::uintptr_t base, SaveLayoutProbe probe, Layout configured) noexcept {
    if (base_ || !base || probe.status != SaveLayoutStatus::ready || !probe.layout.valid() ||
        probe.declared_total != static_cast<unsigned>(probe.layout.total()) || !configured.valid()) return false;
    allocate_ = image_read<ListStorage::Allocate>(base, malloc_import);
    release_ = image_read<ListStorage::Release>(base, free_import);
    if (!allocate_ || !release_) return false;
    base_ = base;
    saved_ = target_ = probe.layout;
    if (saved_.units > Layout{}.units)
        target_.buildings = std::max(saved_.buildings, std::min(configured.buildings, 32000 - saved_.units));

    for (auto*& table : object_buffers_) {
        table = static_cast<void**>(allocate_(target_.total() * sizeof(void*)));
        if (!table) { cancel(); return false; }
    }
    for (auto*& table : unit_buffers_) {
        table = static_cast<void**>(allocate_(target_.units * sizeof(void*)));
        if (!table) { cancel(); return false; }
    }
    return true;
}

bool LoadStorage::reserve_object_path() noexcept {
    if (!base_) return false;
    if (!path_reserve_) path_reserve_ = allocate_(native_object_path_size);
    return path_reserve_ != nullptr;
}

bool LoadStorage::prepare_unit_view(unsigned owner, int slot) noexcept {
    if (!base_ || owner >= unit_buffers_.size() || slot < 0 || slot >= saved_.units ||
        image_read<ListStorage::Allocate>(base_, malloc_import) != allocate_ ||
        image_read<ListStorage::Release>(base_, free_import) != release_) return false;
    auto* const list = reinterpret_cast<std::byte*>(base_ + unit_lists_rva + owner * native_list_stride);
    auto** const table = read<void**>(list, 16);
    const auto length = read<int>(list, 4);
    const auto capacity = read<int>(list, 8);
    if (read<std::uintptr_t>(list) != base_ + unit_list_vtable || length < 0 || length > capacity ||
        length > target_.units || capacity > maximum_capacity || capacity < 0 ||
        (capacity > 0) != (table != nullptr)) return false;
    const auto* objects = image_read<const std::byte*>(base_, objects_global);
    if (!objects) return false;
    if (table) {
        for (unsigned i = 0; i < unit_buffers_.size(); ++i) {
            if ((i != owner && image_read<void*>(base_, unit_lists_rva + i * native_list_stride + 16) == table) ||
                read<void*>(objects, 4 + i * native_list_stride + 16) == table) return false;
        }
    }
    if (capacity > slot) return true;
    auto** const replacement = unit_buffers_[owner];
    if (!replacement) return false;
    if (length) std::copy_n(table, length, replacement);
    std::fill(replacement + length, replacement + target_.units, nullptr);
    write(list, 16, std::exchange(unit_buffers_[owner], nullptr));
    write(list, 8, target_.units);
    if (table) release_(table);
    return true;
}

bool LoadStorage::publish() noexcept {
    if (!base_ || image_read<ListStorage::Allocate>(base_, malloc_import) != allocate_ ||
        image_read<ListStorage::Release>(base_, free_import) != release_) return false;
    ListStorage objects;
    if (!objects.prepare(base_, saved_, target_, true, &object_buffers_)) { cancel(); return false; }

    struct View {
        void** table{};
        int length{};
        int capacity{};
        bool replace{};
    };
    std::array<View, 10> views{};
    auto* unit_lists = reinterpret_cast<std::byte*>(base_ + unit_lists_rva);
    for (unsigned owner = 0; owner < views.size(); ++owner) {
        const auto* descriptor = unit_lists + owner * native_list_stride;
        auto& view = views[owner];
        view.table = read<void**>(descriptor, 0x10);
        view.length = read<int>(descriptor, 4);
        view.capacity = read<int>(descriptor, 8);
        const auto aliases = [&](const auto& other) { return view.table == other.table; };
        if (read<std::uintptr_t>(descriptor) != base_ + unit_list_vtable || view.length < 0 ||
            view.length > view.capacity || view.length > target_.units || view.capacity > maximum_capacity ||
            (view.capacity > 0) != (view.table != nullptr) ||
            (view.table && (std::any_of(views.begin(), views.begin() + owner, aliases) ||
                            std::ranges::any_of(objects.prior_, aliases)))) {
            cancel();
            return false;
        }
        view.replace = objects.prior_[owner].table && view.capacity < target_.units;
        if (view.replace) {
            if (view.length) std::copy_n(view.table, view.length, unit_buffers_[owner]);
            std::fill(unit_buffers_[owner] + view.length, unit_buffers_[owner] + target_.units, nullptr);
        }
    }

    // Publish both native views before calling the game heap to retire either set of tables.
    if (!objects.publish_descriptors()) { cancel(); return false; }
    for (unsigned owner = 0; owner < views.size(); ++owner) {
        if (!views[owner].replace) continue;
        auto* descriptor = unit_lists + owner * native_list_stride;
        write(descriptor, 0x10, std::exchange(unit_buffers_[owner], nullptr));
        write(descriptor, 8, target_.units);
    }
    for (const auto& view : views)
        if (view.replace && view.table) release_(view.table);
    cancel();
    return true;
}

LoadTransition::~LoadTransition() {
    if (load_transition == this) load_transition = nullptr;
}

std::vector<HookRequest> LoadTransition::plans(std::uintptr_t base, bool include_shared_result) {
    std::vector<HookRequest> requests{
        {"object capacity before saved objects", loaded_game_data, {0x53,0xe8,0x5d,0x15,0x0b,0}, HookKind::mid_hook,
            reinterpret_cast<void*>(before_saved_objects), nullptr, load_feature, "ronmodbase"},
        {"object capacity before unit view", loaded_object_data, {0x83,0x7b,0x04,0,0x0f,0x84,0xf1,0,0,0}, HookKind::mid_hook,
            reinterpret_cast<void*>(before_units_rebuild), nullptr, load_feature, "ronmodbase"},
    };
    if (include_shared_result) {
        auto result = shared_result_plans();
        std::ranges::move(result, std::back_inserter(requests));
    }
    requests.push_back({"object capacity native load pause", pause_loaded_game, {0xc7,0x80,0x58,0x05,0,0,0,0,0,0},
        HookKind::guard, nullptr, nullptr, load_feature, "ronmodbase", {}, true});
    requests.push_back({"object capacity saved list envelope", saved_object_list,
        {0x51,0x53,0x8b,0xce,0xe8,0xc3,0x92,0xe0,0xff}, HookKind::mid_hook,
        reinterpret_cast<void*>(before_saved_object_list), nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity saved list unwind", objects_walker_return,
        {0x5f,0x5e,0x5b,0x8b,0xe5,0x5d,0xc2,0x04,0x00}, HookKind::guard,
        nullptr, nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity saved list result", saved_object_list_return,
        {0x83,0xc6,0x1c,0x83,0xef,0x01}, HookKind::mid_hook,
        reinterpret_cast<void*>(after_saved_object_list), nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity native table allocation result", native_table_allocation,
        {0x8a,0x45,0xf3,0x8b,0x4d,0xec}, HookKind::mid_hook,
        reinterpret_cast<void*>(after_saved_table_allocation), nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity native object factory failure", native_factory_error_branch,
        {0x85,0xff,0x0f,0x85,0x9f,0x00,0x00,0x00}, HookKind::mid_hook,
        reinterpret_cast<void*>(saved_object_factory_error), nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity native object allocation result", native_object_result,
        {0x8b,0x4e,0x10,0x89,0x04,0xb9}, HookKind::mid_hook,
        reinterpret_cast<void*>(after_saved_object_allocation), nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity reserve saved object path", native_object_payload,
        {0x8b,0x01,0x53,0xff,0x50,0x7c}, HookKind::mid_hook,
        reinterpret_cast<void*>(before_saved_object_payload), nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity saved object path result", native_object_path_result,
        {0x89,0x45,0xf0,0xc7,0x45,0xfc,0,0,0,0}, HookKind::mid_hook,
        reinterpret_cast<void*>(after_saved_object_path_allocation), nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity saved path array input", native_path_array_start,
        {0x8d,0x4d,0xf4,0x51,0x8d,0x4d,0xf0}, HookKind::mid_hook,
        reinterpret_cast<void*>(before_saved_path_array), nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity saved path array unwind", native_path_array_return,
        {0x8b,0x4d,0xf4,0x5f,0x5e,0x64,0x89,0x0d,0,0,0,0,0x5b,0x8b,0xe5,0x5d,0xc2,0x08,0},
        HookKind::guard, nullptr, nullptr, load_feature, "ronmodbase"});
    const auto strings = static_cast<std::uint32_t>(base + internal_strings_slot);
    std::vector<std::uint8_t> next_field{0xa1,0,0,0,0};
    std::memcpy(next_field.data() + 1, &strings, sizeof(strings));
    const auto register_reader = [&](const char* name, unsigned continuation, unsigned exit,
                                     void (*callback)(safetyhook::Context&) noexcept,
                                     std::vector<std::uint8_t> exit_bytes) {
        requests.push_back({name, continuation, next_field, HookKind::mid_hook,
            reinterpret_cast<void*>(callback), nullptr, load_feature, "ronmodbase"});
        requests.push_back({name, exit, std::move(exit_bytes), HookKind::guard,
            nullptr, nullptr, load_feature, "ronmodbase"});
    };
    requests.push_back({"object capacity early unit registration", 0x26222d,
        {0x0f,0xbf,0x47,0x0a,0x50,0x0f,0xb6,0x47,9}, HookKind::mid_hook,
        reinterpret_cast<void*>(before_saved_unit_registration), nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity subobject exit", 0x2622a1,
        {0x5f,0x5e,0x5b,0x5d,0xc2,4,0}, HookKind::guard, nullptr, nullptr, load_feature, "ronmodbase"});
    register_reader("object capacity subobject result", 0x247856, 0x24791e, after_saved_subobject,
        {0x8b,0x4d,0xf4,0x5f,0x5e,0x64,0x89,0x0d,0,0,0,0,0x8b,0xe5,0x5d,0xc2,4,0});
    register_reader("object capacity unit path result", 0x20cf50, 0x20d028, after_saved_path_reader<0x20d028>,
        {0x5f,0x5e,0x5d,0xc2,0x04,0});
    requests.push_back({"object capacity unit movement", 0x20cfbc,
        {0x8b,0x17,0x8d,0x86,0xb7,0,0,0}, HookKind::mid_hook,
        reinterpret_cast<void*>(before_saved_unit_movement), nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity native unit movement transfer", 0x20cfc4,
        {0x50,0x8d,0x46,0x48,0x8b,0xcf,0x50,0xff,0x12,0x57,0x8d,0x8e,0xb8,0,0,0,0xe8,0xd7,0x08,0xe6,0xff},
        HookKind::guard, nullptr, nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity unit order flag", 0x20cfd9, {0xf6,0x47,0x0c,0x04,0x74,0x0c},
        HookKind::guard, nullptr, nullptr, load_feature, "ronmodbase", {}, true});
    requests.push_back({"object capacity unit orders", 0x20cfdf,
        {0x57,0x8d,0x8e,0xc8,0,0,0}, HookKind::mid_hook,
        reinterpret_cast<void*>(before_saved_unit_orders), nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity native order transfer", 0x20cfe6,
        {0xe8,0x85,0x32,0x12,0}, HookKind::guard, nullptr, nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity unit graphics flag", 0x20cfeb, {0xf6,0x47,0x0c,8,0x74,0x37},
        HookKind::guard, nullptr, nullptr, load_feature, "ronmodbase", {}, true});
    requests.push_back({"object capacity order factory", 0x330550, {0x55,0x8b,0xec,0x6a,0xff},
        HookKind::guard, nullptr, nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity unit figures", 0x20cff1,
        {0x51,0x57,0x8d,0x8e,0xe4,0,0,0}, HookKind::mid_hook,
        reinterpret_cast<void*>(before_saved_unit_figures), nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity native figure transfer", 0x20cff9,
        {0xe8,0x32,0x0f,0xe6,0xff}, HookKind::guard, nullptr, nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity figure tail", 0x20cffe,
        {0x83,0x7f,4,0,0x74,0x24,0x8b,0x8e,0xe8,0,0,0,0x3b,0x8e,0xec,0,0,0,0x7d,0x16,
         0x8b,0x86,0xf4,0,0,0,0xc7,4,0x88,0,0,0,0,0x41,0x3b,0x8e,0xec,0,0,0,0x7c,0xea},
        HookKind::guard, nullptr, nullptr, load_feature, "ronmodbase", {}, true});
    requests.push_back({"object capacity figure fields", 0x1e0210,
        {0x55,0x8b,0xec,0x8b,0x55,8,0x8d,0x81,0xa3,0,0,0,0x56,0x50,0x8d,0x41,8,
         0x8b,0xca,0x8b,0x32,0x50,0xff,0x16,0x5e,0x5d,0xc2,4,0},
        HookKind::guard, nullptr, nullptr, load_feature, "ronmodbase"});
    for (const auto site : {0x1dbc60u, 0x1e04c0u})
        requests.push_back({"object capacity figure lifetime", site, {0x55,0x8b,0xec,0x6a,0xff},
            HookKind::guard, nullptr, nullptr, load_feature, "ronmodbase"});
    register_reader("object capacity animal path result", 0x1d7eb0, 0x1d7f26, after_saved_path_reader<0x1d7f26>,
        {0x5f,0x5e,0x5d,0xc2,0x04,0});
    register_reader("object capacity wall path result", 0x242520, 0x242586, after_saved_path_reader<0x242586>,
        {0x5f,0x5e,0x5d,0xc2,0x04,0});
    // EDI is saved only after the building's must_walk check, between these two returns.
    requests.push_back({"object capacity building path result", 0x22f2a8, next_field, HookKind::mid_hook,
        reinterpret_cast<void*>(after_saved_path_reader<0x22f35b, true>), nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity building queue result", 0x22f322,
        {0x8b,0x13,0x8d,0x86,0xb6,0,0,0}, HookKind::mid_hook,
        reinterpret_cast<void*>(after_saved_building_queue), nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity building gather transfer", 0x22f32a,
        {0x50,0x8d,0x86,0xb4,0,0,0,0x8b,0xcb,0x50,0xff,0x12,0x51,0x53,0x8d,0x8e,0x98,0,0,0,
         0xe8,0xed,0x28,0xe4,0xff,0x53,0x8d,0x8e,0xb8,0,0,0,0xe8,0x51,0x15,0xe4,0xff,
         0x8b,0x13,0x8d,0x46,0x6c,0x57,0x50,0x8b,0xcb,0xff,0x12},
        HookKind::guard, nullptr, nullptr, load_feature, "ronmodbase", {}, true});
    requests.push_back({"object capacity gather factory", 0x70e90, {0x55,0x8b,0xec,0x6a,0xff},
        HookKind::guard, nullptr, nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity building exits", 0x22f35a,
        {0x5f,0x5e,0x5b,0x8b,0xe5,0x5d,0xc2,0x04,0}, HookKind::guard, nullptr, nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity saved queue input", 0x230610,
        {0x8b,0x03,0x8d,0x4e,0x04}, HookKind::mid_hook,
        reinterpret_cast<void*>(before_saved_building_queue), nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity saved queue exit", 0x23065e,
        {0x5f,0x5e,0x5b,0x5d,0xc2,0x04,0}, HookKind::guard, nullptr, nullptr, load_feature, "ronmodbase"});
    std::vector<std::uint8_t> pool_check{0x83,0x3c,0x85,0,0,0,0,0};
    const auto counts = base + queue_pool_counts;
    std::memcpy(pool_check.data() + 3, &counts, sizeof(counts));
    requests.push_back({"object capacity queue pool sizes", 0x230952, pool_check, HookKind::guard,
        nullptr, nullptr, load_feature, "ronmodbase", {}, true});
    std::vector<std::uint8_t> node_check{0x8b,0x0d,0,0,0,0,0x3b,0x0d,0,0,0,0};
    const auto length = base + queue_node_recycler + 8;
    const auto capacity = base + queue_node_recycler + 4;
    std::memcpy(node_check.data() + 2, &length, sizeof(length));
    std::memcpy(node_check.data() + 8, &capacity, sizeof(capacity));
    for (const auto site : {0x726e5u, 0x72759u})
        requests.push_back({"object capacity queue node stack", site, node_check, HookKind::guard,
            nullptr, nullptr, load_feature, "ronmodbase", {}, true});
    requests.push_back({"object capacity queue allocation", 0x2309a7,
        {0x8b,0x07,0x8d,0x04,0x80}, HookKind::mid_hook,
        reinterpret_cast<void*>(after_queue_allocation), nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity queue allocation exit", 0x2309d0,
        {0x8b,0x4d,0xf4,0x5f,0x64,0x89,0x0d,0,0,0,0,0x5e,0x8b,0xe5,0x5d,0xc2,0x04,0},
        HookKind::guard, nullptr, nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity object payload result", native_payload_next_object,
        {0x47,0x3b,0xfa,0x7c,0xe8}, HookKind::mid_hook,
        reinterpret_cast<void*>(after_saved_object_payload), nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity native factory unwind", native_factory_return,
        {0x8b,0x4d,0xf4,0x8b,0xc7,0x5f,0x64,0x89,0x0d,0,0,0,0,0x8b,0xe5,0x5d,0xc2,0x04,0x00},
        HookKind::guard, nullptr, nullptr, load_feature, "ronmodbase"});
    requests.push_back({"object capacity native list unwind", native_list_walker_return,
        {0x8b,0x4d,0xf4,0x5f,0x5e,0x64,0x89,0x0d,0,0,0,0,0x5b,0x8b,0xe5,0x5d,0xc2,0x08,0x00},
        HookKind::guard, nullptr, nullptr, load_feature, "ronmodbase"});
    return requests;
}

std::array<HookRequest, 3> LoadTransition::shared_result_plans() {
    constexpr char feature[] = "native_load_result";
    return {{
        {"native save walker result", after_walker, {0x8b,0x06,0x8b,0xce,0xff,0x50,0x18}, HookKind::mid_hook,
            reinterpret_cast<void*>(after_save_walker), nullptr, feature, "ronmodbase"},
        {"native save walker cleanup", walker_cleanup, {0xc7,0x45,0xfc,0xff,0xff,0xff,0xff,
            0x8d,0x8d,0x34,0xff,0xff,0xff,0xe8,0xc4,0x99,0x47,0}, HookKind::guard,
            nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"native save loader return", native_load_return, {0x8b,0xe5,0x5d,0xc2,0x04,0}, HookKind::guard,
            nullptr, nullptr, feature, "ronmodbase", {}, true},
    }};
}

bool LoadTransition::begin(FreshInitialization& owner, void* loader, SaveLayoutProbe probe,
                           std::optional<Layout> recorded_layout, void* stream) noexcept {
    if (mutation_.owns_lock() || load_transition || !loader || probe.status != SaveLayoutStatus::ready ||
        !probe.layout.valid() || probe.declared_total != static_cast<unsigned>(probe.layout.total())) return false;
    std::unique_lock mutation{owner.mutation_gate_, std::try_to_lock};
    if (!mutation.owns_lock()) return false;
    const auto base = owner.base_;
    game_ = image_read<std::byte*>(base, game_global);
    if (!game_ || ((probe.layout != Layout{} || owner.active_ != Layout{}) && !native_callbacks_ready(base)))
        return false;
    saved_ = target_ = probe.layout;
    if (recorded_layout && (!recorded_layout->valid() || recorded_layout->units != saved_.units ||
        recorded_layout->buildings < saved_.buildings || (saved_.units == Layout{}.units && *recorded_layout != saved_)))
        return false;
    if (saved_ == Layout{} && owner.active_ == saved_) {
        mutation_ = std::move(mutation);
        owner_ = &owner;
        return true;
    }

    if (saved_ != Layout{}) {
        if (!storage_.reserve(base, probe, recorded_layout.value_or(owner.configured_))) return false;
        target_ = storage_.target();
        if (recorded_layout && target_ != *recorded_layout) return false;
    }
    try {
        to_saved_ = operand_plan(owner.active_, saved_);
        if (target_ != saved_) {
            to_target_ = operand_plan(saved_, target_);
            restore_saved_ = operand_plan(target_, saved_);
        }
    } catch (...) { return false; }
    mutation_ = std::move(mutation);
    owner_ = &owner;
    loader_ = loader;
    stream_ = stream;
    phase_ = Phase::checked;
    load_transition = this;
    return true;
}

bool LoadTransition::start_reconstruction() noexcept {
    if (!owner_) return true;
    if (reconstruction_started_ || game_ != image_read<std::byte*>(owner_->base_, game_global)) return false;
    owner_->published_game_ = nullptr;
    reconstruction_started_ = true;
    return true;
}

bool LoadTransition::completed() const noexcept {
    return phase_ == Phase::native || phase_ == Phase::published;
}

bool LoadTransition::commit_reconstruction() noexcept {
    if (!owner_) return true;
    if (!reconstruction_started_ || !completed() || game_ != image_read<std::byte*>(owner_->base_, game_global))
        return false;
    owner_->published_game_ = game_;
    return true;
}

bool LoadTransition::writing_objects(const safetyhook::Context& context) const noexcept {
    return context.ebx == reinterpret_cast<std::uintptr_t>(loader_) && read<int>(loader_, 4) == 1;
}

bool LoadTransition::native_playing_is_clear() const noexcept {
    // The input walker clears playing after restoring the serialized Game block.
    // Network and window callbacks can still run while this flag is clear.
    return image_read<std::byte*>(owner_->base_, game_global) == game_ && read<int>(game_, game_playing) == 0;
}

bool LoadTransition::apply(std::span<const HookRequest> requests) noexcept {
    try { return owner_->manager_->rewrite_byte_group(owner_->module_, operand_feature, requests); }
    catch (...) { return false; }
}

void LoadTransition::abort_walker(safetyhook::Context& context) noexcept {
    phase_ = Phase::failed;
    runtime_event("Object capacity load declined during native object reconstruction");
    context.eip = owner_->base_ + walker_cleanup;
}

void LoadTransition::enter_objects(safetyhook::Context& context) noexcept {
    if (!writing_objects(context)) return;
    const PreserveThreadState preserve;
    const auto base = owner_->base_;
    const auto* starts = image_read<const int*>(base, starts_global);
    const auto* ends = image_read<const int*>(base, ends_global);
    if (phase_ != Phase::checked || !native_playing_is_clear() ||
        ((saved_ != Layout{} || owner_->active_ != Layout{}) && !native_callbacks_ready(base)) ||
        starts != reinterpret_cast<const int*>(base + starts_rva) ||
        ends != reinterpret_cast<const int*>(base + ends_rva) || starts[0] != 0 ||
        starts[1] != saved_.units || starts[2] != saved_.total() || ends[0] != saved_.units ||
        ends[1] != saved_.total() || ends[2] != saved_.total() || read<int>(game_, native_total) != saved_.total() ||
        !apply(to_saved_)) { abort_walker(context); return; }

    owner_->active_ = saved_;
    phase_ = Phase::saved;
}

void LoadTransition::check_object_list(safetyhook::Context& context) noexcept {
    if (!writing_objects(context) || saved_ == Layout{}) return;
    const PreserveThreadState preserve;
    const auto base = owner_->base_;
    const auto objects = image_read<std::uintptr_t>(base, objects_global);
    constexpr unsigned serialized_lists = 9;
    const auto remaining = context.edi;
    if (phase_ == Phase::saved && native_playing_is_clear() && remaining > 0 && remaining <= serialized_lists &&
        objects && context.esi == objects + 4 + (serialized_lists - remaining) * native_list_stride &&
        read<std::uintptr_t>(reinterpret_cast<const void*>(context.esi)) == base + list_vtable && stream_ &&
        stream_ == read<void*>(loader_, 0x14) &&
        SimulationStateDispatch::verify_saved_object_list(stream_, base, maximum_capacity)) {
        loading_list_ = reinterpret_cast<std::byte*>(context.esi);
        return;
    }

    // Leave Objects::walk_data through its normal epilogue before any argument has been pushed.
    // The surrounding save walker then uses the shared load-failure path.
    phase_ = Phase::failed;
    context.eip = base + objects_walker_return;
}

bool LoadTransition::inside_object_list(const safetyhook::Context& context) const noexcept {
    return loading_list_ && phase_ == Phase::saved && context.esi == reinterpret_cast<std::uintptr_t>(loading_list_) &&
        writing_objects(context);
}

void LoadTransition::finish_object_list(safetyhook::Context& context) noexcept {
    if (!loading_list_ || context.esi != reinterpret_cast<std::uintptr_t>(loading_list_) || !writing_objects(context))
        return;
    loading_list_ = nullptr;
    loading_object_ = 0;
    if (phase_ == Phase::failed) context.eip = owner_->base_ + objects_walker_return;
}

void LoadTransition::check_table_allocation(safetyhook::Context& context) noexcept {
    if (!inside_object_list(context) || read<void*>(loading_list_, 0x10)) return;
    // The native allocator has already retired the old table and recorded the attempted capacity.
    write(loading_list_, 4, 0);
    write(loading_list_, 8, 0);
    phase_ = Phase::failed;
    context.eip = owner_->base_ + native_list_walker_return;
}

void LoadTransition::return_failed_object_allocation(safetyhook::Context& context) noexcept {
    if (!loading_list_ || phase_ != Phase::saved || context.edi != 0 ||
        read<std::uintptr_t>(reinterpret_cast<const void*>(context.ebp), 4) != owner_->base_ + native_object_result)
        return;

    // The factory has returned its allocation state to the normal SEH sentinel.
    // Return the native null result without opening its reentrant error dialog.
    context.eip = owner_->base_ + native_factory_return;
}

void LoadTransition::check_object_allocation(safetyhook::Context& context) noexcept {
    if (context.eax || !inside_object_list(context)) return;
    auto* const slots = read<void**>(loading_list_, 0x10);
    const auto length = read<int>(loading_list_, 4);
    const auto capacity = read<int>(loading_list_, 8);
    if (!slots || length <= 0 || length > capacity || capacity > maximum_capacity ||
        context.edi >= static_cast<unsigned>(length)) std::terminate();

    // Remaining entries still contain occupancy markers. Native cleanup expects real pointers or null.
    std::fill(slots + context.edi, slots + length, nullptr);
    phase_ = Phase::failed;
    context.eip = owner_->base_ + native_list_walker_return;
}

void LoadTransition::prepare_object_payload(safetyhook::Context& context) noexcept {
    if (!inside_object_list(context)) return;
    const PreserveThreadState preserve;
    if (!storage_.reserve_object_path()) {
        // Every slot is a real pointer or null before the native payload loop starts.
        phase_ = Phase::failed;
        context.eip = owner_->base_ + native_list_walker_return;
        return;
    }
    loading_object_ = context.ecx;
}

void LoadTransition::prepare_unit_registration(safetyhook::Context& context) noexcept {
    if (phase_ != Phase::saved || !loading_list_ || !loading_object_ ||
        context.edi != loading_object_ || !writing_objects(context)) return;
    const PreserveThreadState preserve;
    const auto* const object = reinterpret_cast<const void*>(loading_object_);
    if (!bound_input() || !storage_.prepare_unit_view(read<std::uint8_t>(object, 9), read<std::int16_t>(object, 10))) {
        phase_ = Phase::failed;
        context.eip = owner_->base_ + 0x2622a1;
    }
}

void LoadTransition::finish_subobject(safetyhook::Context& context) noexcept {
    if (phase_ == Phase::failed && loading_list_ && loading_object_ && context.edi == loading_object_ &&
        context.esi == reinterpret_cast<std::uintptr_t>(loader_)) context.eip = owner_->base_ + 0x24791e;
}

void LoadTransition::provide_object_path(safetyhook::Context& context) noexcept {
    if (!context.eax && loading_object_ && phase_ == Phase::saved && context.edi == loading_object_ &&
        context.esi == reinterpret_cast<std::uintptr_t>(loader_)) {
        // The native constructor and vector destructor now own the same game-heap block.
        context.eax = reinterpret_cast<std::uintptr_t>(storage_.take_object_path());
    }
}

bool LoadTransition::read_coordinate_array(std::byte* array, int stride) noexcept {
    // The same header precedes four-byte path entries and eight-byte mining coordinates.
    if (stride != 4 && stride != 8) return false;
    if (read<void*>(array, 0x10) || read<int>(array, 4) || read<int>(array, 8)) return false;
    const auto exact = [&](std::span<std::uint8_t> bytes) {
        return SimulationStateDispatch::read_saved_bytes(stream_, owner_->base_, bytes);
    };
    std::array<std::uint8_t, 4> count{};
    if (!exact(count)) return false;
    const auto length = read<int>(count.data());
    if (!length) return true;
    std::array<std::uint8_t, 7> header{};
    if (length < 0 || !exact(header)) return false;
    const auto capacity = read<int>(header.data());
    if (capacity < length || capacity > std::numeric_limits<int>::max() / stride) return false;

    auto* const data = static_cast<std::uint8_t*>(storage_.allocate_(capacity * stride));
    if (!data) return false;
    if (!exact({data, static_cast<std::size_t>(length * stride)})) {
        storage_.release_(data);
        return false;
    }
    write(array, 0x10, data);
    write(array, 8, capacity);
    write(array, 0xc, read<std::int16_t>(header.data(), 4));
    write(array, 0x14, header[6]);
    write(array, 4, length);
    return true;
}

void LoadTransition::read_object_path_array(safetyhook::Context& context) noexcept {
    if (!loading_list_ || !loading_object_ || phase_ != Phase::saved || !writing_objects(context)) return;
    auto* const array = read<std::byte*>(reinterpret_cast<const void*>(loading_object_), 0x44);
    if (!array || context.edi != reinterpret_cast<std::uintptr_t>(array)) return;
    const auto* const frame = reinterpret_cast<const std::byte*>(context.ebp);
    if (read<std::uintptr_t>(frame, 4) != owner_->base_ + native_path_array_caller) return;

    const PreserveThreadState preserve;
    if (!bound_input() || !read_coordinate_array(array, 4)) {
        phase_ = Phase::failed;
    }
    context.eip = owner_->base_ + native_path_array_return;
}

bool LoadTransition::bound_input() const noexcept {
    const auto table = read<std::uintptr_t>(loader_);
    return (table == owner_->base_ + 0x730c88 || table == owner_->base_ + 0x73c530) &&
        read<std::uintptr_t>(reinterpret_cast<const void*>(table)) == owner_->base_ + 0x3d950 &&
        stream_ && read<void*>(loader_, 0x14) == stream_;
}

bool LoadTransition::read_movement_contents(std::byte* unit) noexcept {
    auto* const path = unit + 0xb8;
    if (read<void*>(path) || read<int>(path, 4) || read<int>(path, 8)) return false;

    // Unit::walk_data saves its fixed fields, then the path stack header without its pointer.
    constexpr std::size_t fixed_size = 0xb7 - 0x48;
    constexpr std::size_t point_size = 16;
    std::array<std::uint8_t, fixed_size + 9> fields{};
    if (!SimulationStateDispatch::read_saved_bytes(stream_, owner_->base_, fields)) return false;
    const auto* const header = fields.data() + fixed_size;
    const int capacity = read<int>(header);
    const int length = read<int>(header, 4);
    if (length < 0 || capacity < length || !header[8] ||
        capacity > std::numeric_limits<int>::max() / static_cast<int>(point_size)) return false;

    std::uint8_t* points{};
    if (capacity) {
        points = static_cast<std::uint8_t*>(storage_.allocate_(capacity * point_size));
        if (!points) return false;
        if (length && !SimulationStateDispatch::read_saved_bytes(stream_, owner_->base_, {points, length * point_size})) {
            storage_.release_(points);
            return false;
        }
        // Native construction zeroes the unused slots as well.
        std::memset(points + length * point_size, 0, (capacity - length) * point_size);
    }
    std::memcpy(unit + 0x48, fields.data(), fixed_size);
    write(path, 0, points);
    std::memcpy(path + 4, header, 9);
    return true;
}

void LoadTransition::read_unit_movement(safetyhook::Context& context) noexcept {
    if (phase_ != Phase::saved || !loading_list_ || !loading_object_ || context.esi != loading_object_ ||
        context.edi != reinterpret_cast<std::uintptr_t>(loader_) || read<int>(loader_, 4) != 1) return;
    const PreserveThreadState preserve;
    if (bound_input() && read_movement_contents(reinterpret_cast<std::byte*>(loading_object_))) {
        context.eip = owner_->base_ + 0x20cfd9;
    } else {
        phase_ = Phase::failed;
        context.eip = owner_->base_ + 0x20d028;
    }
}

// The fixed order walkers call only slot zero. Keep their native virtual-base adjustments.
struct OrderInput {
    virtual void transfer(std::uint8_t* first, std::uint8_t* last) noexcept {
        if (ok) ok = first && last > first &&
            SimulationStateDispatch::read_saved_bytes(stream, base, {first, static_cast<std::size_t>(last - first)});
    }
    int loading{1};
    void* stream{};
    std::uintptr_t base{};
    bool ok{true};
};

bool LoadTransition::read_patrol(std::byte* order, int type) noexcept {
    // Both patrol classes serialize the shared UnitOrder flag twice, around the coordinate arrays.
    auto* const root = order - (type == 17 ? 0x60 : 0x5c);
    const auto exact = [&](std::byte* p, std::size_t size) {
        return SimulationStateDispatch::read_saved_bytes(stream_, owner_->base_,
            {reinterpret_cast<std::uint8_t*>(p), size});
    };
    if (!exact(order + 4, 1) || !exact(root + 0x3c, 4)) return false;
    for (auto offset : {4, 0x20}) {
        auto* const array = root + offset;
        // PatrolOrder::clear reserves one element on each axis, even for an empty patrol.
        auto* const initial = read<void*>(array, 0x10);
        if (read<int>(array, 8) != 1 || read<int>(array, 4)) return false;
        if (initial) storage_.release_(initial);
        write(array, 0x10, static_cast<void*>(nullptr));
        write(array, 8, 0);
        if (!read_coordinate_array(array, 4)) return false;
    }
    return exact(order + 4, 1) && exact(root + 0x44, type == 17 ? 24 : 20);
}

bool LoadTransition::read_saved_ring(std::byte* list, RingKind kind, std::span<std::uint8_t> trailing) noexcept {
    const bool gather = kind == RingKind::gather;
    if (read<void*>(list, 12) || read<int>(list, 16) || read<void*>(list, 20)) return false;
    const auto base = owner_->base_;
    std::array<std::uint8_t, 4> count{};
    if (!SimulationStateDispatch::read_saved_bytes(stream_, base, count)) return false;
    const int length = read<int>(count.data());
    if (length < 0) return false;
    const auto finish = [&]() noexcept {
        return trailing.empty() || SimulationStateDispatch::read_saved_bytes(stream_, base, trailing);
    };
    if (!length) return finish();
    auto* const pool = reinterpret_cast<std::byte*>(base + (gather ? 0x88d900 : 0x88da90));
    const auto available = read<int>(pool, 8);
    auto** const entries = read<std::byte**>(pool);
    if (available < 0 || available > read<int>(pool, 4) || (available && !entries)) return false;
    std::byte* head{};
    int built{};
    // The native list destructor recycles nodes only. Delete orders through their adjusted
    // virtual destructors on failure, without needing any more allocations to roll back.
    const auto rollback = [&]() noexcept {
        while (built) {
            auto* const node = head;
            head = read<std::byte*>(node);
            auto* const value = read<void*>(node, 8);
            if (gather) storage_.release_(value);
            else {
                using Destroy = void*(__thiscall*)(void*, unsigned);
                read<Destroy>(read<void*>(value))(value, 1);
            }
            if (--built >= available) storage_.release_(node - 4);
            else std::memset(node, 0, 16);
        }
        return false;
    };
    for (int i = 0; i < length; ++i) {
        std::array<std::uint8_t, 5> header{};
        if (!SimulationStateDispatch::read_saved_bytes(stream_, base, header)) return rollback();
        const auto type = read<int>(header.data());
        if (gather ? type != 0 : (type < 1 || type > 27 || type == 5)) return rollback();

        // Native pop writes through a failed allocation. Reserve its one-element vector ourselves.
        const bool recycled = i < available;
        auto* const block = recycled ? nullptr : static_cast<std::byte*>(storage_.allocate_(20));
        if (!recycled && !block) return rollback();
        auto* const node = recycled ? entries[available - i - 1] : block + 4;
        if (!node) return rollback();
        using OrderFactory = std::byte*(__fastcall*)(int);
        using PointFactory = std::byte*(__thiscall*)(void*, int);
        auto* const value = gather ? reinterpret_cast<PointFactory>(base + 0x70e90)(list, type)
                                   : reinterpret_cast<OrderFactory>(base + 0x330550)(type);
        if (!value) {
            if (block) storage_.release_(block);
            return rollback();
        }
        if (block) write(block, 0, 1);
        auto* const tail = head ? read<std::byte*>(head, 4) : node;
        write(node, 0, head ? head : node);
        write(node, 4, tail);
        write(node, 8, value);
        write(node, 12, header[4]);
        if (head) {
            write(tail, 0, node);
            write(head, 4, node);
        }
        head = node;
        ++built;
        if (gather) {
            if (read<std::uintptr_t>(value) != base + 0x742168 ||
                !SimulationStateDispatch::read_saved_bytes(stream_, base,
                    {reinterpret_cast<std::uint8_t*>(value + 4), 9})) return rollback();
        } else if (type == 17 || type == 22) {
            if (!read_patrol(value, type)) return rollback();
        } else {
            OrderInput input;
            input.stream = stream_;
            input.base = base;
            using Walk = void(__thiscall*)(void*, OrderInput*);
            read<Walk>(read<void*>(value), 8)(value, &input);
            if (!input.ok) return rollback();
        }
    }
    if (!finish()) return rollback();
    write(pool, 8, std::max(available - length, 0));
    write(list, 20, head);
    write(list, 16, length);
    write(list, 12, head);
    write(list, 8, std::uint8_t{}); // Native cursor caches the reset metric before its transfer.
    return true;
}

void LoadTransition::read_unit_orders(safetyhook::Context& context) noexcept {
    if (phase_ != Phase::saved || !loading_list_ || !loading_object_ || context.esi != loading_object_ ||
        context.edi != reinterpret_cast<std::uintptr_t>(loader_) || read<int>(loader_, 4) != 1) return;
    const PreserveThreadState preserve;
    if (bound_input() && read_saved_ring(reinterpret_cast<std::byte*>(loading_object_) + 0xc8, RingKind::orders)) {
        context.eip = owner_->base_ + 0x20cfeb;
    } else {
        phase_ = Phase::failed;
        context.eip = owner_->base_ + 0x20d028;
    }
}

bool LoadTransition::read_unit_figures(std::byte* array) noexcept {
    if (read<int>(array, 4) || read<int>(array, 8) || read<void*>(array, 0x10)) return false;
    const auto base = owner_->base_;
    const auto exact = [&](std::span<std::uint8_t> bytes) {
        return SimulationStateDispatch::read_saved_bytes(stream_, base, bytes);
    };
    std::array<std::uint8_t, 4> count{};
    if (!exact(count)) return false;
    const int length = read<int>(count.data());
    if (!length) return true;
    std::array<std::uint8_t, 7> header{};
    if (length < 0 || !exact(header)) return false;
    const int capacity = read<int>(header.data());
    if (capacity < length || capacity > std::numeric_limits<int>::max() / 4) return false;

    auto** const slots = static_cast<std::uint8_t**>(storage_.allocate_(capacity * sizeof(void*)));
    if (!slots) return false;
    // Keep presence bytes at the end of the table. Each pointer replaces only bytes already consumed.
    auto* const present = reinterpret_cast<std::uint8_t*>(slots + capacity) - length;
    std::array<std::uint8_t, 6> repeated{};
    if (!exact({present, static_cast<std::size_t>(length)}) || !exact(repeated) ||
        std::memcmp(repeated.data(), header.data(), repeated.size()) != 0) {
        storage_.release_(slots);
        return false;
    }

    using Construct = void*(__thiscall*)(void*, int);
    using Destroy = void(__thiscall*)(void*);
    int built{};
    const auto rollback = [&]() noexcept {
        while (built) {
            if (auto* const guy = slots[--built]) {
                reinterpret_cast<Destroy>(base + 0x1e04c0)(guy);
                storage_.release_(guy - 4);
            }
        }
        storage_.release_(slots);
        return false;
    };
    for (int i = 0; i < length; ++i) {
        const auto occupied = present[i];
        if (occupied > 1) return rollback();
        slots[i] = nullptr;
        if (occupied) {
            auto* const block = static_cast<std::uint8_t*>(storage_.allocate_(0xf4));
            if (!block) return rollback();
            write(block, 0, 1); // The game's vector destructor expects a one-element header.
            reinterpret_cast<Construct>(base + 0x1dbc60)(block + 4, 1);
            slots[i] = block + 4;
        }
        ++built;
    }
    for (int i = 0; i < length; ++i)
        if (slots[i] && !exact({slots[i] + 8, 0x9b})) return rollback();

    write(array, 0x10, slots);
    std::memcpy(array + 8, header.data(), repeated.size());
    write(array, 0x14, header[6]);
    write(array, 4, length);
    return true;
}

void LoadTransition::load_unit_figures(safetyhook::Context& context) noexcept {
    if (phase_ != Phase::saved || !loading_list_ || !loading_object_ || context.esi != loading_object_ ||
        context.edi != reinterpret_cast<std::uintptr_t>(loader_) || read<int>(loader_, 4) != 1) return;
    const PreserveThreadState preserve;
    if (bound_input() && read_unit_figures(reinterpret_cast<std::byte*>(loading_object_) + 0xe4)) {
        context.eip = owner_->base_ + 0x20cffe; // Keep native clearing of unused slots.
    } else {
        phase_ = Phase::failed;
        context.eip = owner_->base_ + 0x20d028;
    }
}

bool LoadTransition::reserve_queue_node_slot(int size) noexcept {
    const unsigned pool = size == 2 ? 0 : size == 10 ? 1 : 2;
    const auto count = image_read<int>(owner_->base_, queue_pool_counts + pool * 0x1c);
    if (!count) return true;

    // Removing a pooled queue returns its node to a separate native pointer stack.
    // Secure that slot before the list is unlinked, so a failed growth leaves both intact.
    auto* const stack = reinterpret_cast<std::byte*>(owner_->base_ + queue_node_recycler);
    auto* const entries = read<void**>(stack);
    const auto capacity = read<int>(stack, 4);
    const auto length = read<int>(stack, 8);
    if (count < 0 || length < 0 || length > capacity || (capacity && !entries)) return false;
    if (length < capacity) return true;

    const int increment = read<std::int8_t>(stack, 12);
    const int growth = increment < 0 ? std::max(capacity, 1) : increment;
    constexpr int max_entries = std::numeric_limits<int>::max() / static_cast<int>(sizeof(void*));
    if (!growth || capacity > max_entries - growth) return false;
    const auto next = capacity + growth;
    auto* const replacement = static_cast<void**>(storage_.allocate_(next * sizeof(void*)));
    if (!replacement) return false;
    if (length) std::memcpy(replacement, entries, length * sizeof(void*));
    write(stack, 0, replacement);
    write(stack, 4, next);
    if (entries) storage_.release_(entries);
    return true;
}

bool LoadTransition::read_queue_contents(std::byte* queue) noexcept {
    if (read<int>(queue) || read<void*>(queue, 4)) return false;
    std::array<std::uint8_t, 4> count{};
    if (!SimulationStateDispatch::read_saved_bytes(stream_, owner_->base_, count)) return false;
    const auto size = read<int>(count.data());
    if (!size) return true;
    if (size != 2 && size != 10 && size != 20) return false;

    // Each native 20-byte slot has only 18 serialized bytes. Read all slots before touching the pool.
    constexpr std::size_t stored = 18;
    std::array<std::uint8_t, 20 * stored> packed;
    if (!SimulationStateDispatch::read_saved_bytes(stream_, owner_->base_, {packed.data(), size * stored}))
        return false;
    if (!reserve_queue_node_slot(size)) return false;
    using Init = void(__thiscall*)(void*, int);
    initializing_queue_ = queue;
    reinterpret_cast<Init>(owner_->base_ + 0x2307d0)(queue, size);
    initializing_queue_ = nullptr;
    auto* const slots = read<std::byte*>(queue, 4);
    if (!slots || read<int>(queue) != size) return false;
    for (int i = 0; i < size; ++i)
        std::memcpy(slots + i * 20, packed.data() + i * stored, stored);
    return true;
}

void LoadTransition::check_queue_allocation(safetyhook::Context& context) noexcept {
    if (!initializing_queue_ || context.edi != reinterpret_cast<std::uintptr_t>(initializing_queue_) ||
        read<void*>(initializing_queue_, 4)) return;
    write(initializing_queue_, 0, 0);
    context.eip = owner_->base_ + 0x2309d0;
}

void LoadTransition::read_building_queue(safetyhook::Context& context) noexcept {
    if (!loading_list_ || !loading_object_ || phase_ != Phase::saved || !writing_objects(context) ||
        context.esi != loading_object_ + 0x88 ||
        read<std::uintptr_t>(reinterpret_cast<const void*>(context.ebp), 4) != owner_->base_ + 0x22f322) return;
    const PreserveThreadState preserve;
    if (!bound_input() || !read_queue_contents(reinterpret_cast<std::byte*>(context.esi))) phase_ = Phase::failed;
    context.eip = owner_->base_ + 0x23065e;
}

bool LoadTransition::read_gather_contents(std::byte* building) noexcept {
    auto* const mining = building + 0x98;
    auto* const list = building + 0xb8;
    const auto base = owner_->base_;
    if (read<int>(mining, 4) || read<std::uintptr_t>(list) != base + 0x7426a8 ||
        image_read<std::uintptr_t>(base, 0x7426ac) != base + 0x70e90) return false;

    std::array<std::uint8_t, 2> terrain{};
    std::array<std::uint8_t, 4> original_type{};
    std::array<std::byte, 0x18> staged{};
    // Empty arrays keep their constructor's growth step. Preserve the building's existing
    // five-slot reservation until the complete list and trailing type have been read.
    write(staged.data(), 12, read<std::int16_t>(mining, 12));
    if (!SimulationStateDispatch::read_saved_bytes(stream_, base, terrain) ||
        !read_coordinate_array(staged.data(), 8)) return false;
    auto* const data = read<void*>(staged.data(), 16);
    if (!read_saved_ring(list, RingKind::gather, original_type)) {
        if (data) storage_.release_(data);
        return false;
    }
    auto* const prior = read<void*>(mining, 16);
    std::memcpy(mining + 4, staged.data() + 4, 10);
    write(mining, 16, data);
    write(mining, 20, staged[20]);
    std::memcpy(building + 0xb4, terrain.data(), terrain.size());
    std::memcpy(building + 0x6c, original_type.data(), original_type.size());
    if (prior) storage_.release_(prior);
    return true;
}

void LoadTransition::finish_building_queue(safetyhook::Context& context) noexcept {
    if (phase_ == Phase::failed) {
        unwind_object_path(context, context.ebx, 0x22f35a);
        return;
    }
    if (phase_ != Phase::saved || !loading_list_ || !loading_object_ ||
        context.esi != loading_object_ || !writing_objects(context)) return;
    const PreserveThreadState preserve;
    if (!bound_input() || !read_gather_contents(reinterpret_cast<std::byte*>(loading_object_)))
        phase_ = Phase::failed;
    context.eip = owner_->base_ + 0x22f35a;
}

void LoadTransition::unwind_object_path(safetyhook::Context& context, std::uintptr_t walker, unsigned exit) noexcept {
    if (phase_ == Phase::failed && loading_list_ && loading_object_ && context.esi == loading_object_ &&
        walker == reinterpret_cast<std::uintptr_t>(loader_)) {
        context.eip = owner_->base_ + exit;
    }
}

void LoadTransition::finish_object_payload(safetyhook::Context& context) noexcept {
    if (phase_ == Phase::failed && loading_list_ && context.esi == reinterpret_cast<std::uintptr_t>(loading_list_) &&
        writing_objects(context)) {
        context.eip = owner_->base_ + native_list_walker_return;
    }
}

void LoadTransition::publish_objects(safetyhook::Context& context) noexcept {
    if (!writing_objects(context)) return;
    const PreserveThreadState preserve;
    if (phase_ != Phase::saved || !native_playing_is_clear() ||
        ((saved_ != Layout{} || target_ != Layout{}) && !native_callbacks_ready(owner_->base_))) {
        abort_walker(context);
        return;
    }
    if (!to_target_.empty() && !apply(to_target_)) { abort_walker(context); return; }
    if (saved_ != Layout{} && !storage_.publish()) {
        if (!restore_saved_.empty() && !apply(restore_saved_)) {
            runtime_event("Object capacity load failure: could not restore saved instruction layout");
            // Do not admit simulation with bounds that no longer describe the loaded objects.
            owner_->active_ = target_;
        }
        abort_walker(context);
        return;
    }
    owner_->active_ = target_;
    phase_ = Phase::published;
}

void LoadTransition::return_failure(safetyhook::Context& context) noexcept {
    if (phase_ != Phase::failed || context.esi != reinterpret_cast<std::uintptr_t>(loader_)) return;
    reject_native_load(context, owner_->base_, game_);
}

void LoadTransition::reject_native_load(safetyhook::Context& context, std::uintptr_t base, const void* expected_game) noexcept {
    const PreserveThreadState preserve;
    if (auto* game = image_read<std::byte*>(base, game_global); game && game == expected_game) {
        write(game, game_playing, 0);
        write(game, game_loading, 0);
    }
    write(reinterpret_cast<void*>(base), 0x806254, 1);
    const auto* frame = reinterpret_cast<const std::byte*>(context.ebp);
    context.ebx = read<std::uintptr_t>(frame - 8);
    context.esi = read<std::uintptr_t>(frame - 12);
    context.edi = read<std::uintptr_t>(frame - 16);
    context.eax = native_load_failure;
    context.eip = base + native_load_return;
}

}
