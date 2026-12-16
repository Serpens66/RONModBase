#include "core/platform.hpp"
#include "game/ee2024/build.hpp"
#include "game/ee2024/group_append.hpp"
#include "game/ee2024/object_lifetimes.hpp"
#include "hooks/simulation_state.hpp"
#include "game/ee2024/selection_overflow.hpp"
#include "game/ee2024/selection_orders_service.hpp"
#include "game/ee2024/selection_named_spells.hpp"
#include "game/ee2024/selection_spell.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
using namespace rf::selection_overflow;
constexpr unsigned owner = 1;
constexpr unsigned player = 2;
constexpr unsigned primary = 0xa8d434;
constexpr unsigned object_init = 0x247750;
constexpr unsigned group_add = 0x316c10;
constexpr unsigned group_kill = 0x316a50;
constexpr unsigned group_clear = 0x317270;
constexpr unsigned group_copy = 0x316220;
constexpr unsigned bulk_clear = 0x317300;
constexpr unsigned object_close = 0x25e710;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template <class T>
void put(void* address, unsigned offset, T value) {
    std::memcpy(static_cast<std::uint8_t*>(address) + offset, &value, sizeof value);
}

template <class T>
T read(const void* address, unsigned offset = 0) {
    T value;
    std::memcpy(&value, static_cast<const std::uint8_t*>(address) + offset, sizeof value);
    return value;
}

template <class T>
void write_mapped(std::uint8_t* image, unsigned rva, T value) {
    auto* const address = image + rva;
    DWORD protection{};
    require(VirtualProtect(address, sizeof value, PAGE_EXECUTE_WRITECOPY, &protection) != FALSE,
            "Could not make a private fixture page writable");
    put(address, 0, value);
    DWORD previous{};
    require(VirtualProtect(address, sizeof value, protection, &previous) &&
            FlushInstructionCache(GetCurrentProcess(), address, sizeof value), "Could not publish fixture bytes");
}

void relocate_guards(std::uint8_t* image) {
    const auto mapped = read<std::uint32_t>(image + 0x316221) - 0x80620c;
    const auto live = reinterpret_cast<std::uintptr_t>(image);
    constexpr std::array<std::pair<unsigned, unsigned>, 4> relocations{{
        {0x316221, 0x80620c}, {0x316a55, 0x806204}, {0x317306, primary + 4}, {0x32838f, 0x88d25c},
    }};
    for (const auto& [operand, target] : relocations) {
        require(read<std::uint32_t>(image + operand) == mapped + target, "Fixture relocation mismatch");
        if (mapped != live) write_mapped(image, operand, live + target);
    }
}

int __fastcall no(void*, void*) { return 0; }
int __fastcall yes(void*, void*) { return 1; }
int __fastcall captain(void* unit, void*) { return read<std::int16_t>(unit, 0x8e) < 0; }

__declspec(naked) void return_void() { __asm ret }

void observe_enter_exit(safetyhook::Context& context) {
    context.eax = read<int>(reinterpret_cast<void*>(context.ecx), 0x94);
    context.eip = reinterpret_cast<std::uintptr_t>(return_void);
}

const std::array<rf::HookRequest, 1> probes{{
    {"observe native entering predicate", 0x20a6f0, {0x83,0xb9,0xdc,0,0,0,0},
     rf::HookKind::mid_hook, reinterpret_cast<void*>(observe_enter_exit)},
}};

const rf::HookRequest& site(const auto& requests, unsigned rva) {
    const auto found = std::find_if(requests.begin(), requests.end(), [rva](const auto& item) { return item.rva == rva; });
    require(found != requests.end(), "Expected selection hook is absent");
    return *found;
}

class Fixture {
public:
    Fixture(std::uint8_t* image, const std::vector<rf::HookRequest>& requests) : image_(image), requests_(requests) {
        put(console_.data(), 0x298, owner);
        put(console_.data(), 0x2a0, player);
        write_mapped(image, 0x806210, console_.data());
        write_mapped(image, 0x8061d0, console_.data());
        write_mapped(image, primary + 4, 3);
        write_mapped(image, primary + 8, 3);
        write_mapped(image, primary + 0x10, groups_.data());
        write_mapped(image, 0x80ab74 + owner * 0x1c + 4, 32768);
        write_mapped(image, 0x80ab74 + owner * 0x1c + 8, 32768);
        write_mapped(image, 0x80ab74 + owner * 0x1c + 0x10, objects_.data());
        write_mapped(image, 0x80aeb0 + owner * 0x1c + 4, 138);
        write_mapped(image, 0x80aeb0 + owner * 0x1c + 8, 138);
        write_mapped(image, 0x80aeb0 + owner * 0x1c + 0x10, units_.data());
        put(group_ptr(), 0x0c, 128);
        put(group_ptr(), 0x4a, std::uint8_t{owner});
        for (int i = 0; i < 128; ++i) put(group_ptr(), 0x8cc + i * 2, static_cast<std::int16_t>(i));
        base_table_[8 / 4] = reinterpret_cast<std::uintptr_t>(no);
        base_table_[0xc / 4] = reinterpret_cast<std::uintptr_t>(no);
        base_table_[0x18 / 4] = reinterpret_cast<std::uintptr_t>(no);
        unit_table_ = base_table_;
        unit_table_[8 / 4] = reinterpret_cast<std::uintptr_t>(yes);
        unit_table_[0x18 / 4] = reinterpret_cast<std::uintptr_t>(yes);
        unit_table_[0xe8 / 4] = reinterpret_cast<std::uintptr_t>(captain);
        set_object(5, 0);
        set_object(130, 1);
        set_object(131, 2, 132);
        set_object(132, 3, -1, 133);
        set_object(133, 4, 132);
        set_object(134, 5);
        set_object(32767, 6);
        set_object(135, 7, -1, -1, true);
        put(data_[7].data(), 0x94, 1);
    }

    void verify() {
        const auto initial_epoch = world_generation();
        require(initial_epoch && !contains(group(), 130, owner, 1), "Expected empty starting sidecar");
        const auto unselected_target = capture_identity(owner, 134);
        require(unselected_target && is_live(*unselected_target) && !contains(group(), 134, owner, 1),
                "A live command target required selection membership");
        require(!capture_identity(owner, -1) && !capture_identity(owner, 32768) && !capture_identity(-1, 134) &&
                !capture_identity(owner, 136), "An invalid or empty target slot acquired an identity");
        invoke(group_add, 135);
        invoke(group_add, -1);
        invoke(group_add, 32768);
        invoke(group_add, 130, 3);
        invoke(group_add, 130, owner, 0, reinterpret_cast<std::uintptr_t>(groups_.data()));
        invoke(group_add, 5);
        require(!snapshot(group(), members_), "Invalid, stock, other-owner or entering candidates reached the sidecar");

        invoke(group_add, 130);
        invoke(group_add, 130);
        invoke(group_add, 131);
        invoke(group_add, 134);
        require(snapshot(group(), members_) == 3 && members_[0].index == 130 && members_[1].index == 132 &&
                members_[2].index == 133, "Captain/link order, duplicate handling or bounded storage differed");
        const auto original = members_[0], former_captain = members_[1];
        require(!contains(group(), 131, owner, 1) && contains(group(), 132, owner, 1) &&
                is_live(former_captain), "Displayed membership did not use the normalized captain");
        const auto foreign = reinterpret_cast<std::uintptr_t>(groups_.data());
        require(!contains(foreign, 132, owner, 1) && !snapshot(foreign, members_),
                "Overflow leaked into secondary or native groups");

        put(data_[3].data(), 8, std::uint8_t{0});
        require(!contains(group(), 132, owner, 1) && contains(group(), 132, owner, 0) && !is_live(former_captain),
                "Native alive predicate was lost for sidecar IDs");
        require(snapshot(group(), members_) == 2 && members_[1].index == 133,
                "Snapshot did not compact dead recipients while retaining order");
        invoke(object_init, 130);
        require(!contains(group(), 130, owner, 1) && !is_live(original),
                "Same-index, same-pointer, same-UID reuse retained the previous identity");
        invoke(group_add, 130);
        invoke(group_add, 32767);
        require(snapshot(group(), members_) == 3 && members_[0].index == 133 && members_[1].index == 130 &&
                members_[2].index == 32767 && members_[1].uid == original.uid &&
                members_[1].object == original.object && members_[1].generation != original.generation,
                "Reused and signed-high indices did not get a fresh ordered identity");
        const auto retained = members_[1];

        invoke(group_kill, 133, owner, 1);
        require(!contains(group(), 133, owner, 1) && snapshot(group(), members_) == 2,
                "Native Kill did not detach an extra member");
        invoke(group_copy, 0, owner, 0, group(), group());
        invoke(group_copy, 0, owner, 0, foreign, group());
        require(snapshot(group(), members_) == 2 && is_live(retained), "Aliased or secondary copy canceled the primary sidecar");
        invoke(group_copy, 0, owner, 0, group(), foreign);
        require(!snapshot(group(), members_) && is_live(retained), "Replacement copy leaked extras or killed a queued identity");
        invoke(group_add, 130);
        invoke(group_clear, 0);
        require(!snapshot(group(), members_) && is_live(retained), "Native Clear did not keep world identity separate");

        require(is_live(*unselected_target), "Replacing the selection invalidated an unrelated target");
        put(data_[5].data(), 8, std::uint8_t{0});
        require(!capture_identity(owner, 134) && !is_live(*unselected_target), "A dead target stayed eligible");
        invoke(object_init, 134);
        put(data_[5].data(), 8, std::uint8_t{1});
        const auto replacement_target = capture_identity(owner, 134);
        require(replacement_target && !is_live(*unselected_target) && is_live(*replacement_target) &&
                replacement_target->uid == unselected_target->uid && replacement_target->object == unselected_target->object,
                "A target with reused slot, UID and pointer kept the previous identity");

        invoke(group_add, 130);
        invoke(bulk_clear, 0);
        require(!snapshot(group(), members_) && !is_live(retained) && !is_live(*replacement_target) && world_generation() != initial_epoch,
                "Bulk reset retained a former world identity");
        invoke(group_add, 130);
        require(snapshot(group(), members_) == 1, "Could not repopulate selection after reset");
        const auto after_reset = members_[0];
        invoke(object_close, 0);
        require(!snapshot(group(), members_) && !is_live(after_reset), "Closing native objects retained queued recipients");
        require(read<int>(group_ptr(), 0x0c) == 128 && read<std::int16_t>(group_ptr(), 0x8cc + 127 * 2) == 127,
                "Storage wrote the original count or list");
    }

private:
    void* group_ptr() { return groups_.data() + player * 0x9f0; }
    std::uintptr_t group() { return reinterpret_cast<std::uintptr_t>(group_ptr()); }

    void set_object(int index, int record, std::int16_t parent = -1, std::int16_t next = -1, bool force_unit = false) {
        auto& object = data_[record];
        const bool unit = force_unit || parent >= 0 || next >= 0;
        put(object.data(), 0, unit ? unit_table_.data() : base_table_.data());
        put(object.data(), 8, std::uint8_t{1});
        put(object.data(), 9, std::uint8_t{owner});
        put(object.data(), 0xa, static_cast<std::int16_t>(index));
        put(object.data(), 0x30, std::uint16_t{17});
        put(object.data(), 0x8e, parent);
        put(object.data(), 0x90, next);
        objects_[index] = reinterpret_cast<std::uintptr_t>(object.data());
        if (unit) units_[index] = objects_[index];
    }

    void invoke(unsigned rva, int index, int leader = owner, int flag = 0, std::uintptr_t receiver = 0,
                std::uintptr_t copy_source = 0) {
        std::array<int, 5> args{0, index, leader, flag, 0};
        if (rva == object_init) args = {0, leader, 0, index, 0};
        safetyhook::Context context{};
        context.ecx = receiver ? receiver : group();
        context.edx = copy_source;
        context.esp = reinterpret_cast<std::uintptr_t>(args.data());
        context.eip = reinterpret_cast<std::uintptr_t>(image_ + rva);
        using Callback = void (*)(safetyhook::Context&);
        reinterpret_cast<Callback>(site(requests_, rva).destination)(context);
        require(context.eip == reinterpret_cast<std::uintptr_t>(image_ + rva),
                "Storage hook consumed a native group or object operation");
    }

    std::uint8_t* image_;
    const std::vector<rf::HookRequest>& requests_;
    std::array<std::uint8_t, 0x2a4> console_{};
    std::array<std::uint8_t, 3 * 0x9f0> groups_{};
    std::array<std::uintptr_t, 32768> objects_{};
    std::array<std::uintptr_t, 138> units_{};
    std::array<std::array<std::uint8_t, 0x98>, 8> data_{};
    std::array<std::uintptr_t, 0xe8 / 4 + 1> base_table_{}, unit_table_{};
    std::array<Member, 4> members_{};
};

void require_guards(const auto& requests, const std::uint8_t* image) {
    for (const auto& request : requests)
        require(std::equal(request.expected.begin(), request.expected.end(), image + request.rva),
                "Wrong native storage bytes or incomplete rollback");
}

constexpr int tested_ability = 0x28b;
std::uintptr_t spell_primary;
int stock_caster;
unsigned base_calls, extra_calls, snapshot_calls;
bool invalid_scratch;

std::size_t spell_snapshot(std::uintptr_t group, std::span<Member> output) noexcept {
    ++snapshot_calls;
    if (group != spell_primary || output.size() < 130)
        return 0;
    for (int i = 0; i < 130; ++i)
        output[i] = Member{130 + i, owner};
    return 130;
}

int __fastcall query_spell(std::uintptr_t group, void*, int type) noexcept {
    if (group == spell_primary || group == spell_primary + 1) {
        ++base_calls;
        return stock_caster;
    }
    const auto* const data = reinterpret_cast<const void*>(group);
    const auto count = read<int>(data, 0x0c);
    const auto first = read<std::int16_t>(data, 0x8cc);
    const auto bucket = extra_calls++ % 2;
    if (type != tested_ability || read<std::uint8_t>(data, 0x4a) != owner ||
        count != (bucket ? 2 : 128) || first != (bucket ? 258 : 130)) {
        invalid_scratch = true;
        return -1;
    }
    for (int i = 0; i < count; ++i) {
        if (read<std::int16_t>(data, 0x8cc + i * 2) != first + i)
            invalid_scratch = true;
    }
    return bucket ? 259 : -1;
}

int activation_result{}, activation_calls{};
std::uintptr_t activation_group{};
int activation_mode{}, activation_owner{};

int __fastcall native_activation_probe(std::uintptr_t group, void*, int mode, int requested_owner) {
    ++activation_calls;
    activation_group = group;
    activation_mode = mode;
    activation_owner = requested_owner;
    return activation_result;
}

__declspec(naked) int __cdecl invoke_activation(int, std::uintptr_t, std::uintptr_t, int, int) {
    __asm {
        push ebp
        mov ebp, esp
        mov ecx, [ebp + 0x0c]
        push dword ptr [ebp + 0x18]
        push dword ptr [ebp + 0x14]
        call dword ptr [ebp + 0x10]
        cmp esp, ebp
        je balanced
        mov eax, -2
    balanced:
        mov esp, ebp
        pop ebp
        ret
    }
}

void verify_activation_bridge(std::uint8_t* image, rf::HookManager& manager) {
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    const auto activation = rf::selection_named_spells::activation_plans(base);
    require_guards(activation, image);
    const auto core_count = manager.count();
    manager.install_additional("named caster activation", activation);
    require(manager.count() == core_count + activation.size() && manager.recheck() == 0,
            "The activation bridge must share the named caster's hook plan");
    require(manager.remove("named caster activation"), "Could not roll back spell activation on its own");
    require_guards(activation, image);

    const auto& call = activation.front();
    const auto stock_guard = std::ranges::find_if(activation, [](const auto& hook) { return hook.rva == 0x308290; });
    require(stock_guard != activation.end(), "Missing stock spell activation ABI guard");
    auto probe = *stock_guard;
    probe.kind = rf::HookKind::inline_hook;
    probe.destination = reinterpret_cast<void*>(native_activation_probe);
    probe.allow_sharing = false;
    manager.install_additional("observe native activation arguments", std::span(&probe, 1));
    manager.install_additional("invoke activation bridge", std::span(&call, 1));

    const auto displacement = read<std::int32_t>(image + call.rva + 1);
    const auto bridge = base + call.rva + 5 + displacement;
    const auto group = reinterpret_cast<std::uintptr_t>(image);
    activation_calls = 0;
    activation_result = 7;
    require(invoke_activation(0x275, group, bridge, 1, -1) == 7 &&
            activation_calls == 1 && activation_group == group && activation_mode == 1 && activation_owner == -1,
            "The bridge must preserve the original calling convention, scope, and positive result");
    activation_result = 0;
    require(invoke_activation(0x299, group, bridge, 1, -1) == 0 && activation_calls == 2,
            "An unrelated spell must keep the original activation refusal");
    require(manager.remove("invoke activation bridge") && manager.remove("observe native activation arguments"),
            "Activation ABI probes did not roll back");
    require_guards(activation, image);
}

void verify_spell_caster_queries(std::uint8_t* image, rf::HookManager& manager) {
    std::array<std::uint8_t, 0x9f0> selection{};
    put(selection.data(), 0x4a, std::uint8_t{owner});
    spell_primary = reinterpret_cast<std::uintptr_t>(selection.data());
    constexpr int types_count = 0x2ac;
    std::array<std::uintptr_t, types_count> spell_entries{}, type_entries{};
    std::array<std::uint8_t, 0x1c> spell_list{}, types_list{};
    std::array<std::uint8_t, 0x200> pack{};
    put(pack.data(), 4, tested_ability);
    spell_entries[tested_ability] = type_entries[tested_ability] = reinterpret_cast<std::uintptr_t>(pack.data());
    const auto init_table = [](auto& table, auto& entries) {
        put(table.data(), 4, types_count);
        put(table.data(), 8, types_count);
        put(table.data(), 0x10, entries.data());
    };
    init_table(spell_list, spell_entries);
    init_table(types_list, type_entries);
    write_mapped(image, 0x8061a8, spell_list.data());
    write_mapped(image, 0xa85dcc, types_list);

    const auto sites = rf::selection_spell::plans(reinterpret_cast<std::uintptr_t>(image), spell_snapshot);
    const std::array<rf::HookRequest, 2> stubs{{
        {"spellcaster query probe", 0x30ca10, {0x55,0x8b,0xec,0x83,0xec,0x18},
         rf::HookKind::inline_hook, reinterpret_cast<void*>(query_spell)},
        {"valid spellcaster query probe", 0x30c770, {0x55,0x8b,0xec,0x83,0xec,0x14},
         rf::HookKind::inline_hook, reinterpret_cast<void*>(query_spell)},
    }};
    manager.install("caster query probe", stubs);
    manager.install_additional("options caster queries", sites);
    using Query = int (__thiscall *)(std::uintptr_t group, int type);
    for (const auto& site : sites) {
        const auto displacement = read<std::int32_t>(image + site.rva + 1);
        const auto address = reinterpret_cast<std::uintptr_t>(image + site.rva + 5) + displacement;
        const auto query = reinterpret_cast<Query>(address);
        base_calls = extra_calls = snapshot_calls = 0;
        stock_caster = 0;
        require(query(spell_primary, tested_ability) == 0 && base_calls == 1 && !snapshot_calls,
                "Stock caster must take precedence, even at object slot zero");
        stock_caster = -1;
        require(query(spell_primary, 0x275) == -1 && base_calls == 2 && !snapshot_calls,
                "Single-caster spell must keep its native lookup");
        require(query(spell_primary + 1, tested_ability) == -1 && base_calls == 3 && !extra_calls,
                "Non-primary selection cannot receive extras");
        base_calls = extra_calls = snapshot_calls = 0;
        invalid_scratch = false;
        require(query(spell_primary, tested_ability) == 259 && base_calls == 1 &&
                extra_calls == 2 && snapshot_calls == 1 && !invalid_scratch,
                "Fallback did not find the sole eligible extra in the second native-sized group");
        put(pack.data(), 0x1c8, 0x1000u);
        require(query(spell_primary, tested_ability) == -1 && base_calls == 2 && snapshot_calls == 1,
                "Live group-cast flag disallows the independent lookup path");
        put(pack.data(), 0x1c8, 0u);
    }
    require(manager.remove("options caster queries") && manager.remove("caster query probe"),
            "Caster probe rollback failed");
    require_guards(sites, image);
    require_guards(stubs, image);
}
}

int wmain(int argc, wchar_t** argv) {
    try {
        require(argc == 2, "Expected the original Steam EE 2024 executable");
        const auto identity = rf::inspect_binary(argv[1]);
        require(rf::is_ee2024(identity), "Fixture executable identity rejected");
        const rf::Handle file(CreateFileW(argv[1], GENERIC_READ, FILE_SHARE_READ, nullptr,
                                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        require(file.get() && file.get() != INVALID_HANDLE_VALUE, "Could not open fixture executable");
        const rf::Handle mapped(CreateFileMappingW(file.get(), nullptr, PAGE_READONLY | SEC_IMAGE, 0, 0, nullptr));
        require(static_cast<bool>(mapped), "Could not map fixture file");
        const auto unmap = [](std::uint8_t* pointer) { UnmapViewOfFile(pointer); };
        const std::unique_ptr<std::uint8_t, decltype(unmap)> image(
            static_cast<std::uint8_t*>(MapViewOfFile(mapped.get(), FILE_MAP_READ, 0, 0, 0)), unmap);
        require(static_cast<bool>(image), "Could not map fixture image");
        relocate_guards(image.get());
        const auto requests = plans(reinterpret_cast<std::uintptr_t>(image.get()), 3);
        require(requests.size() == 7, "The storage must own seven checked native sites");
        require_guards(requests, image.get());

        rf::HookManager manager(image.get(), identity.image_size);
        manager.install("selection storage probes", probes);
        const auto& bad = site(requests, object_init);
        write_mapped(image.get(), bad.rva, std::uint8_t{0x90});
        bool rejected{};
        try { manager.install_additional("shared selection storage", requests); }
        catch (const std::exception&) { rejected = true; }
        write_mapped(image.get(), bad.rva, bad.expected.front());
        require(rejected && manager.count() == probes.size() && manager.recheck() == 0,
                "Guard mismatch installed part of the selection storage group");
        require_guards(requests, image.get());
        manager.install_additional("shared selection storage", requests);
        require(manager.count() == probes.size() + requests.size() && manager.recheck() == 0,
                "Selection storage group did not install intact");
        Fixture(image.get(), requests).verify();
        require(manager.remove("shared selection storage"), "Storage rollback failed");
        require_guards(requests, image.get());
        require(manager.remove("selection storage probes") && manager.count() == 0, "Probe rollback failed");
        require_guards(probes, image.get());
        const auto service = rf::selection_orders_service::plans(reinterpret_cast<std::uintptr_t>(image.get()), 3);
        require(service.size() == 62, "The combined production selection service is missing a checked site");
        require_guards(service, image.get());
        const auto& build = site(service, 0x541c88);
        const rf::HookRequest competing{"earlier build owner", build.rva, build.expected, rf::HookKind::guard,
            nullptr, nullptr, "test_build_observer", "earlier_mod"};
        manager.install("earlier mod", std::span{&competing, 1});
        bool service_rejected{};
        try { manager.install_additional("shared selection service", service); }
        catch (const std::exception&) { service_rejected = true; }
        const auto claimants = manager.overlapping(build.rva, 5);
        require(service_rejected && manager.count() == 1 && claimants.size() == 1 && claimants[0].owner == "earlier_mod",
                "A conflicting Build owner did not decline the whole selection group");
        require_guards(service, image.get());
        require(manager.remove("earlier mod"), "Could not remove the competing test owner");
        manager.install("shared selection service", service);
        require(manager.count() == service.size() && manager.recheck() == 0,
                "The full selection service did not install atomically");
        require(manager.remove("shared selection service") && manager.count() == 0, "Service rollback failed");
        require_guards(service, image.get());

        const auto base = reinterpret_cast<std::uintptr_t>(image.get());
        const auto after_existing_outbox = rf::selection_orders_service::plans(base, 3, false);
        const auto shared_outbox = rf::selection_orders_service::outbox_plans(base);
        require(after_existing_outbox.size() + shared_outbox.size() == service.size(),
            "Use the same native send plan regardless of the order of registrations");

        for (const bool cache_first : {false, true}) {
            const auto group_append = rf::group_append::plan();
            const auto turns = rf::selection_orders_service::outbox_plans(base, !cache_first);
            rf::group_append::bind(base);
            if (cache_first) {
                manager.install("sent group cache", std::span(&group_append, 1));
                rf::group_append::restore_sent_cache_on_failure();
            }
            manager.install("outbox turns", turns);
            if (!cache_first) rf::group_append::restore_sent_cache_on_failure();
            const auto owners = manager.overlapping(rf::group_append::entry_rva, group_append.expected.size());
            require(owners.size() == 1 && owners.front().feature_id == "native_group_append" &&
                    owners.front().kind == rf::HookKind::inline_hook &&
                    manager.count() == shared_outbox.size() && manager.recheck() == 0,
                    "Both cache/outbox reservation orders must share the same native group append");
            require(manager.remove("outbox turns") && (!cache_first || manager.remove("sent group cache")) &&
                    manager.count() == 0, "Could not roll back cache and outbox ownership");
            rf::group_append::unbind();
            require_guards(shared_outbox, image.get());
        }
        rf::SimulationStateDispatch simulation_state;
        auto lifetime = simulation_state.plans(base);
        auto lifetimes = rf::object_lifetimes::plans();
        lifetime.insert(lifetime.end(), lifetimes.begin(), lifetimes.end());
        auto start = rf::object_lifetimes::world_start_plans(base);
        lifetime.insert(lifetime.end(), start.begin(), start.end());

        manager.install("existing shared outbox", shared_outbox);
        manager.install_additional("existing object lifetimes", lifetime);
        manager.install_additional("selection after custom orders", after_existing_outbox);
        require(manager.count() == service.size() + lifetime.size() && manager.recheck() == 0,
            "An earlier custom command sender shares exactly one outbox with the W44 plan");
        require(manager.remove("selection after custom orders") && manager.remove("existing object lifetimes") &&
            manager.remove("existing shared outbox"), "Could not roll back shared-first registration");

        const auto shared_capture = rf::selection_orders_service::capture_plans(base);
        const auto after_existing_capture = rf::selection_orders_service::plans(base, 3, false, false);
        require(after_existing_capture.size() + shared_capture.size() + shared_outbox.size() == service.size(),
            "Native captures and turn hooks must be reserved only once with W44");
        manager.install("group planner outbox", shared_outbox);
        manager.install_additional("group planner capture", shared_capture);
        manager.install_additional("selection after group planner", after_existing_capture);
        require(manager.count() == service.size() && manager.recheck() == 0,
            "An earlier group planner shares the typed capture sites and the outbox");
        require(manager.remove("selection after group planner") && manager.remove("group planner capture") &&
            manager.remove("group planner outbox"), "Could not roll back planner-first registration");

        manager.install("selection before custom orders", service);
        manager.install_additional("later object lifetimes", lifetime);
        const auto named_casts = rf::selection_named_spells::plans(base);
        manager.install_additional("named caster UI and receiver guards", named_casts);
        require(manager.count() == service.size() + lifetime.size() + named_casts.size() && manager.recheck() == 0,
            "The later custom command sender still provisions its object lifetime observations");
        verify_activation_bridge(image.get(), manager);
        const auto spell_options = rf::selection_named_spells::option_plans(base);
        require_guards(spell_options, image.get());
        const auto command_count = manager.count();
        manager.install_additional("named caster options", spell_options);
        require(manager.count() == command_count + spell_options.size() && manager.recheck() == 0,
            "The native option list hook must coexist with named command admission");
        require(manager.remove("named caster options"), "Could not roll back spell options on their own");
        require_guards(spell_options, image.get());

        const auto tooltip = rf::selection_named_spells::tooltip_plans(base);
        require_guards(tooltip, image.get());
        const auto core_count = manager.count();
        const auto tooltip_mana = rf::selection_named_spells::tooltip_mana_plans(base);
        require_guards(tooltip_mana, image.get());
        manager.install_additional("named caster tooltip mana", tooltip_mana);
        manager.install_additional("named caster tooltip", tooltip);
        require(manager.count() == core_count + tooltip_mana.size() + tooltip.size() && manager.recheck() == 0,
            "The tooltip mana branch must coexist with the caster query and named caster");
        require(manager.remove("named caster tooltip mana"), "Could not roll back the mana branch alone");
        require_guards(tooltip_mana, image.get());
        require(manager.count() == core_count + tooltip.size() && manager.recheck() == 0,
            "The tooltip must coexist with the named caster and outbox plans");
        require(manager.remove("named caster tooltip"), "Could not roll back the tooltip on its own");

        auto earlier = tooltip.front();
        earlier.owner = "earlier_tooltip_mod";
        manager.install_additional("earlier spell tooltip", std::span(&earlier, 1));
        bool tooltip_refused{};
        try { manager.install_additional("named caster tooltip", tooltip); }
        catch (const std::exception&) { tooltip_refused = true; }
        require(tooltip_refused && manager.count() == core_count + 1 && manager.recheck() == 0,
            "A competing tooltip must leave the named caster command and existing tooltip intact");
        require(manager.remove("earlier spell tooltip"), "Could not roll back the competing tooltip");
        require_guards(tooltip, image.get());

        require(manager.remove("named caster UI and receiver guards") && manager.remove("later object lifetimes") &&
            manager.remove("selection before custom orders"),
            "Could not roll back W44-first registration");
        require_guards(service, image.get());
        require_guards(lifetime, image.get());
        verify_spell_caster_queries(image.get(), manager);
        reset();
        std::cout << "PASS mapped selection storage, service ownership, generations and rollback\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
