#include "selection_orders_service.hpp"

#include "selection_build_capture.hpp"
#include "host_commands.hpp"
#include "selection_call.hpp"
#include "selection_order_capture.hpp"
#include "selection_orders.hpp"
#include "selection_render.hpp"
#include "selection_spell.hpp"

#include <array>
#include <iterator>
#include <span>
#include <utility>

namespace rf::selection_orders_service {
namespace {

constexpr std::uintptr_t process_turn_rva = 0x53ef10;
constexpr int maximum_order_bytes = 25;

std::uintptr_t image;
selection_orders::Queue queue;
std::array<selection_orders::Recipient, selection_overflow::maximum_supported_extra> recipients;

int append_order(selection_order_capture::Append original, void* package, const std::uint8_t* payload,
                 std::int16_t size, std::uintptr_t group, std::uint32_t) noexcept {
    if (!payload || size <= 0 || size > maximum_order_bytes)
        return original(package, payload, size);

    const auto count = selection_overflow::snapshot(group, recipients);
    const auto generation = selection_overflow::world_generation();
    auto pending = queue.prepare_append(image, reinterpret_cast<std::uintptr_t>(package), group,
        {payload, static_cast<std::size_t>(size)}, std::span{recipients}.first(count), generation);
    const auto result = original(package, payload, size);
    if (pending)
        queue.commit_append(std::move(*pending), result != 0, selection_overflow::world_generation());
    return result;
}

void seal(std::uintptr_t package) noexcept {
    queue.seal_builds(image, package, selection_overflow::world_generation());
}

std::uint64_t begin(std::uintptr_t package, const std::uint8_t* payload) noexcept {
    return queue.begin_build(image, package, payload, selection_overflow::world_generation());
}

void placed(std::uint64_t ticket, int index, int owner, int queue_pos) noexcept {
    queue.placed_build(ticket, index, owner, queue_pos, selection_overflow::world_generation());
}

void end(std::uint64_t ticket) noexcept { queue.end_build(ticket); }

void finish(std::uintptr_t package) noexcept {
    queue.finish_build_package(image, package, selection_overflow::world_generation());
}

int __fastcall process_turn(void* incoming_ecx, void*) {
    queue.drain(image, selection_overflow::world_generation(), selection_overflow::is_live);
    // These calls use the fixed native manager. The incoming ECX may contain a timer intermediate.
    host_commands::drain_outbox();
    using Original = int (__thiscall *)(void*);
    return reinterpret_cast<Original>(image + process_turn_rva)(incoming_ecx);
}

}

std::vector<HookRequest> plans(std::uintptr_t base, unsigned maximum_extra, bool reserve_turn_sites) {
    if (!base || !maximum_extra)
        return {};
    image = base;
    queue.reset();
    auto requests = selection_overflow::plans(base, maximum_extra);
    const auto collect = [&requests](auto additional) {
        requests.insert(requests.end(), std::make_move_iterator(additional.begin()),
                        std::make_move_iterator(additional.end()));
    };
    collect(selection_render::plans(base, selection_overflow::contains));
    collect(selection_order_capture::plans(base, append_order));
    collect(selection_build_capture::plans(base, {seal, begin, placed, end, finish}));
    collect(selection_spell::plans(base));
    if (reserve_turn_sites) collect(turn_plans(base));
    return requests;
}

std::array<HookRequest, 2> turn_plans(std::uintptr_t base) {
    image = base;
    const auto turn = [base](const char* name, unsigned call) {
        return HookRequest{name, call, selection_call::bytes(base + call, base + process_turn_rva),
            HookKind::bytes, nullptr, nullptr, "command_outbox", "ronmodbase",
            selection_call::bytes(base + call, reinterpret_cast<std::uintptr_t>(process_turn))};
    };
    return {turn("command_turn_multi", 0x555636), turn("command_turn_solo", 0x5557ae)};
}

}
