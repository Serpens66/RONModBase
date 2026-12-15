#include "game/ee2024/object_capacity.hpp"
#include "game/ee2024/replay_playback.hpp"
#include "core/platform.hpp"
#include "hooks/preserve_thread_state.hpp"
#include "hooks/simulation_state.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace rf::object_capacity {
namespace {
enum class Value : std::uint8_t {
    units, negative_units, last_unit, negative_last_unit, after_units, total, last_object,
    units_bytes, after_units_bytes, total_bytes, negative_double_unit_boundary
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
constexpr unsigned loaded_game_data = 0x1a2967;
constexpr unsigned game_playing = 0x558;
constexpr unsigned game_loading = 0x55c;
constexpr unsigned saved_object_list = 0x254284;
constexpr unsigned saved_object_list_return = 0x25428d;
constexpr unsigned objects_walker_return = 0x2543ac;
constexpr unsigned native_table_allocation = 0x5d7b5;
constexpr unsigned native_object_result = 0x5d853;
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

bool skip_save_string(SavePrefixReader reader) noexcept {
    std::array<std::uint8_t, 4> count{};
    if (!reader.read(reader.context, count)) return false;
    const auto characters = word(count.data());
    return characters <= 65535 && reader.skip(reader.context, 2 * characters);
}

bool skip_game_info(std::uint32_t version, SavePrefixReader reader) noexcept {
    const auto skip = [&](std::size_t bytes) { return reader.skip(reader.context, bytes); };
    if (!skip(1) || !skip_save_string(reader) || !skip(54)) return false;

    std::array<std::uint8_t, 3> player_prefix{};
    for (unsigned player = 0; player != 8; ++player) {
        if (!reader.read(reader.context, player_prefix)) return false;
        if ((player_prefix[1] & 1) && (!skip(57) || !skip_save_string(reader))) return false;
    }
    const auto workshop = version == current_save_version;
    if (workshop && !skip(8)) return false;
    for (int string = 0; string < 3; ++string)
        if (!skip_save_string(reader)) return false;
    return (!workshop || skip(8)) && skip_save_string(reader);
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
static_assert(std::size(sites) == 203 && valid_inventory());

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

SaveLayoutProbe read_save_layout(std::uint32_t version, SavePrefixReader reader) noexcept {
    if (version != legacy_save_version && version != current_save_version)
        return {SaveLayoutStatus::unsupported_version};
    if (!reader.read || !reader.skip) return {};

    constexpr unsigned console_bytes = 32 + 10 + 116;
    if (!skip_game_info(version, reader) || !reader.skip(reader.context, console_bytes)) return {};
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
    if (!reader.skip(reader.context, 1) || !skip_game_info(version, reader) ||
        !reader.skip(reader.context, num_objects_offset) || !reader.read(reader.context, count)) return {};
    const auto declared = word(count.data());
    const Layout layout{static_cast<int>(units), static_cast<int>(total - units)};
    return {declared == total ? SaveLayoutStatus::ready : SaveLayoutStatus::inconsistent_total, layout, declared};
}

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
    auto load = LoadTransition::plans(include_shared_load_result);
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
        bool prepared{};
        try { prepared = prepare_layout(eligible ? target : Layout{}); }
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

std::vector<HookRequest> LoadTransition::plans(bool include_shared_result) {
    std::vector<HookRequest> requests{
        {"object capacity before saved objects", loaded_game_data, {0xe8,0x94,0xe9,0x3a,0}, HookKind::mid_hook,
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
    if (!game_) return false;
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

void LoadTransition::publish_objects(safetyhook::Context& context) noexcept {
    if (!writing_objects(context)) return;
    const PreserveThreadState preserve;
    if (phase_ != Phase::saved || !native_playing_is_clear()) {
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
