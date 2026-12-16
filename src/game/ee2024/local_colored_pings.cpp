#include "game/ee2024/local_colored_pings.hpp"

#include "game/ee2024/object_lifetimes.hpp"
#include "game/ee2024/selection_call.hpp"
#include "hooks/preserve_thread_state.hpp"

#include <algorithm>
#include <bitset>
#include <cstring>
#include <optional>

namespace rf::local_colored_pings {
namespace {
constexpr std::uintptr_t scene_slot = 0x80620c, add_rva = 0x4c0e50;
constexpr std::uintptr_t clear_call = 0x4c0e59, clear_rva = 0x4ba360;
constexpr std::size_t x_offset = 0x230, y_offset = 0x24c, owner_offset = 0x268;
constexpr std::size_t timer_offset = 0x284, deadline_offset = 0x2a0;
constexpr unsigned first_preview_tag = 0x80;
constexpr unsigned first_transient_tag = first_preview_tag + RONMODBASE_LOCAL_COLORED_PING_MAX;
constexpr unsigned transient_limit = 32;
constexpr int native_list_limit = 2048;
static_assert(first_transient_tag + transient_limit <= 0x100);
std::uintptr_t image{};
thread_local std::uintptr_t preserve_scene{};
thread_local bool skip_next_clear{};

template<class T>
T load(std::uintptr_t address) noexcept {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof value);
    return value;
}

template<class T>
void store(std::uintptr_t address, T value) noexcept {
    std::memcpy(reinterpret_cast<void*>(address), &value, sizeof value);
}

struct PingRecord {
    std::int32_t x{}, y{};
    std::uint32_t deadline{};
    std::uint8_t owner{}, timer{};
    bool operator==(const PingRecord&) const = default;
};

struct List {
    std::uintptr_t scene{};
    std::array<std::uintptr_t, 5> data{};
    int count{};

    PingRecord get(int i) const noexcept {
        return {load<std::int32_t>(data[0] + i * 4), load<std::int32_t>(data[1] + i * 4),
            load<std::uint32_t>(data[4] + i * 4), load<std::uint8_t>(data[2] + i), load<std::uint8_t>(data[3] + i)};
    }

    void put(int i, PingRecord record) const noexcept {
        store(data[0] + i * 4, record.x);
        store(data[1] + i * 4, record.y);
        store(data[2] + i, record.owner);
        store(data[3] + i, record.timer);
        store(data[4] + i * 4, record.deadline);
    }
};

constexpr std::array offsets{x_offset, y_offset, owner_offset, timer_offset, deadline_offset};

std::optional<List> read_list(std::uintptr_t scene) noexcept {
    if (scene < 0x10000) return {};
    List pings{scene, {}, load<int>(scene + x_offset + 4)};
    if (pings.count < 0 || pings.count > native_list_limit) return {};
    for (std::size_t i = 0; i < offsets.size(); ++i) {
        const auto array = scene + offsets[i];
        if (load<int>(array + 4) != pings.count || load<int>(array + 8) < pings.count) return {};
        pings.data[i] = load<std::uintptr_t>(array + 0x10);
        if (pings.count && pings.data[i] < 0x10000) return {};
    }
    return pings;
}

struct Marker {
    PingRecord record{};
    std::uint32_t rgb{};
};

struct Preview {
    std::uintptr_t scene{};
    std::uint64_t revision{};
    std::array<Marker, RONMODBASE_LOCAL_COLORED_PING_MAX> marks{};
    std::size_t count{};

    const Marker* find(PingRecord record) const noexcept {
        const auto index = static_cast<unsigned>(record.timer) - first_preview_tag;
        return index < count && marks[index].record == record ? &marks[index] : nullptr;
    }
};
thread_local Preview preview;

struct Transients {
    std::uintptr_t scene{};
    std::array<std::optional<Marker>, transient_limit> marks{};

    const Marker* find(PingRecord record) const noexcept {
        const auto index = static_cast<unsigned>(record.timer) - first_transient_tag;
        if (index >= marks.size() || !marks[index] || marks[index]->record != record) return nullptr;
        return &*marks[index];
    }
};

thread_local Transients transients;
thread_local std::uint64_t transient_revision{1};

void __fastcall clear_unless_preview(std::uintptr_t scene, void*) noexcept {
    if (preserve_scene == scene && skip_next_clear) {
        skip_next_clear = false;
        return;
    }
    using Clear = void (__thiscall *)(std::uintptr_t);
    reinterpret_cast<Clear>(image + clear_rva)(scene);
}

void paint(int index, std::uintptr_t color) noexcept {
    if (!image) return;
    const auto scene = load<std::uintptr_t>(image + scene_slot);
    const bool has_preview = preview.count && scene == preview.scene &&
        preview.revision == object_lifetimes::live_state().revision();
    const bool has_transients = transients.scene && scene == transients.scene;
    if (!has_preview && !has_transients) return;
    const auto list = read_list(scene);
    if (!list || index < 0 || index >= list->count) return;
    const auto record = list->get(index);
    const auto* mark = has_preview ? preview.find(record) : nullptr;
    if (!mark && has_transients) mark = transients.find(record);
    if (mark) {
        for (unsigned byte = 0; byte < 3; ++byte)
            store(color + byte, static_cast<std::uint8_t>(mark->rgb >> (byte * 8)));
    }
}

void map_color(safetyhook::Context& context) noexcept {
    const PreserveThreadState preserve;
    paint(static_cast<int>(context.ebx), context.ebp - 0x2c);
}

void minimap_color(safetyhook::Context& context) noexcept {
    const PreserveThreadState preserve;
    paint(load<int>(context.ebp - 0x28), context.ebp - 0x5c);
}

void remove_preview(const List& pings) noexcept {
    int retained{};
    for (int i = 0; i < pings.count; ++i) {
        const auto item = pings.get(i);
        if (preview.find(item)) continue;
        if (retained != i) pings.put(retained, item);
        ++retained;
    }
    for (const auto offset : offsets) store(pings.scene + offset + 4, retained);
}

class PreservePings {
public:
    explicit PreservePings(std::uintptr_t scene) noexcept {
        preserve_scene = scene;
        skip_next_clear = true;
    }
    ~PreservePings() {
        skip_next_clear = false;
        preserve_scene = 0;
    }
};

std::optional<PingRecord> append_record(std::uintptr_t base, const List& previous, int owner,
    const RONModBaseLocalColoredPingV1& point, unsigned timer) noexcept {
    const PreservePings preserve(previous.scene);
    using AddPing = void (__thiscall *)(std::uintptr_t, int, int, int, int);
    const auto add = reinterpret_cast<AddPing>(base + add_rva);
    add(previous.scene, point.x, point.y, owner, timer);
    if (skip_next_clear || load<std::uintptr_t>(base + scene_slot) != previous.scene) return {};
    const auto current = read_list(previous.scene);
    if (!current || current->count != previous.count + 1) return {};
    const auto record = current->get(previous.count);
    if (record.x != point.x || record.y != point.y || record.owner != owner || record.timer != timer) return {};
    return record;
}
}

std::array<HookRequest, 6> plans(std::uintptr_t base) {
    constexpr auto feature = "local_colored_pings";
    std::vector<std::uint8_t> world_cmp{0x80,0x3d,0,0,0,0,0};
    store(reinterpret_cast<std::uintptr_t>(world_cmp.data() + 2), static_cast<std::uint32_t>(base + 0xab0fb0));
    return {{
        {"local preview preserve earlier pings", clear_call, selection_call::bytes(base + clear_call, base + clear_rva),
         HookKind::bytes, nullptr, nullptr, feature, "ronmodbase",
         selection_call::bytes(base + clear_call, reinterpret_cast<std::uintptr_t>(clear_unless_preview))},
        {"local preview add ping", add_rva, {0x55,0x8b,0xec,0x51,0x53,0x56,0x57,0x8b,0xd9},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"local preview world color setup", 0x25559e, selection_call::bytes(base + 0x25559e, base + 0x4c3010),
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"local preview world RGB", 0x2555a3, std::move(world_cmp), HookKind::mid_hook,
         reinterpret_cast<void*>(map_color), nullptr, feature, "ronmodbase"},
        {"local preview minimap color setup", 0x4cb0e7, selection_call::bytes(base + 0x4cb0e7, base + 0x4c2db0),
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase", {}, true},
        {"local preview minimap RGB", 0x4cb0ec, {0x8a,0x55,0xa6,0x8a,0x5d,0xa5},
         HookKind::mid_hook, reinterpret_cast<void*>(minimap_color), nullptr, feature, "ronmodbase"},
    }};
}

void attach(std::uintptr_t base) noexcept { image = base; }

bool native_add_ready(std::uintptr_t base) noexcept {
    constexpr std::array<std::uint8_t, 9> prologue{0x55,0x8b,0xec,0x51,0x53,0x56,0x57,0x8b,0xd9};
    constexpr std::array<std::uint8_t, 5> stock{0xe8,0x02,0x95,0xff,0xff};
    if (!base || load<std::array<std::uint8_t, 9>>(base + add_rva) != prologue) return false;
    const auto live = load<std::array<std::uint8_t, 5>>(base + clear_call);
    if (live == stock) return true;
    if (image != base || live.front() != 0xe8) return false;
    const auto displacement = load<std::uint32_t>(base + clear_call + 1);
    return base + clear_call + 5 + displacement == reinterpret_cast<std::uintptr_t>(clear_unless_preview);
}

bool colored_add_ready(std::uintptr_t base) noexcept {
    return image && base == image && !preserve_scene && native_add_ready(base) &&
        load<std::uint32_t>(base + clear_call + 1) ==
            reinterpret_cast<std::uintptr_t>(clear_unless_preview) - (base + clear_call + 5);
}

std::uint64_t revision() noexcept { return transient_revision; }

void reset_transients() noexcept {
    ++transient_revision;
    transients = {};
}

bool append(std::uintptr_t base, int owner, std::uint64_t expected_revision,
    const RONModBaseLocalColoredPingV1& point) noexcept {
    if (expected_revision != transient_revision || owner < 0 || owner >= 8 || point.rgb > 0xffffff ||
        point.x < 0 || point.y < 0 || !colored_add_ready(base)) return false;
    const auto scene = load<std::uintptr_t>(base + scene_slot);
    const auto pings = read_list(scene);
    if (!pings || pings->count >= native_list_limit) return false;

    std::bitset<transient_limit> occupied;
    for (int i = 0; i < pings->count; ++i) {
        const auto slot = static_cast<unsigned>(pings->get(i).timer) - first_transient_tag;
        if (slot < occupied.size()) occupied.set(slot);
    }
    if (occupied.all()) return false;
    if (transients.scene != scene) transients = {scene};
    for (std::size_t slot = 0; slot < occupied.size(); ++slot) {
        if (occupied.test(slot)) continue;
        // Reuse a tag only after its old native row has expired or been cleared.
        const auto timer = first_transient_tag + static_cast<unsigned>(slot);
        const auto record = append_record(base, *pings, owner, point, timer);
        if (!record || expected_revision != transient_revision) return false;
        transients.marks[slot] = Marker{*record, point.rgb};
        return true;
    }
    return false;
}

bool replace(std::uintptr_t base, int owner, std::uint64_t revision,
    std::span<const RONModBaseLocalColoredPingV1> points) noexcept {
    if (owner < 0 || owner >= 8 || points.size() > preview.marks.size() || !colored_add_ready(base)) return false;
    const auto scene = load<std::uintptr_t>(base + scene_slot);
    const auto pings = read_list(scene);
    if (!pings) return false;

    if (preview.scene == scene && preview.revision == revision) remove_preview(*pings);
    preview = {scene, revision};

    for (const auto& point : points) {
        const auto previous = read_list(scene);
        if (!previous || previous->count >= native_list_limit) break;
        const auto timer = first_preview_tag + static_cast<unsigned>(preview.count);
        const auto recorded = append_record(base, *previous, owner, point, timer);
        if (!recorded) break;
        preview.marks[preview.count++] = {*recorded, point.rgb};
    }
    return preview.count == points.size();
}
}
