#include "hooks/renderer_module.hpp"

#include <array>
#include <iostream>
#include <stdexcept>

namespace {
struct Event {
    int listener;
    std::uint32_t phase;
    void* module;
    std::uint32_t supported;
    bool operator==(const Event&) const = default;
};

std::vector<Event> log;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<int Listener>
void __stdcall record(const RONModBaseRendererModuleV1* event) {
    check(event && event->size == sizeof(*event), "Renderer event ABI");
    log.push_back({Listener, event->phase, event->module, event->supported});
    if constexpr (Listener == 1) throw std::runtime_error("subscriber failed");
}

void check_dispatch() {
    constexpr std::uintptr_t base = 0x400000;
    rf::RendererModuleDispatch empty;
    check(!empty.attach() && empty.requests(base).empty(), "No startup hooks without subscribers");

    rf::RendererModuleDispatch dispatcher;
    dispatcher.subscribe(record<1>);
    dispatcher.subscribe(record<2>);
    check(dispatcher.attach(), "Dispatcher attached");
    const auto plan = dispatcher.requests(base);
    check(plan.size() == 2 && plan[0].rva == 0x14aec4 && plan[1].rva == 0x14abcd,
        "Single owner for renderer loader hooks");
    check(plan[0].expected == std::vector<std::uint8_t>{0x68, 0x30, 0x7d, 0xb6, 0x00} &&
          plan[1].expected == std::vector<std::uint8_t>{0x50, 0xff, 0x15, 0xc4, 0x50, 0xac, 0x00},
        "Guards use relocated operands");

    std::array<char, 2> images{};
    void* const first = &images[0];
    void* const second = &images[1];
    dispatcher.loaded(nullptr, false);
    dispatcher.closing(first);
    dispatcher.loaded(first, true);
    dispatcher.loaded(first, true);
    dispatcher.loaded(second, false);
    dispatcher.closing(second);
    dispatcher.closing(first);
    dispatcher.closing(first);
    dispatcher.loaded(second, false);
    dispatcher.closing(second);

    constexpr auto loaded = RONMODBASE_RENDERER_MODULE_LOADED;
    constexpr auto closing = RONMODBASE_RENDERER_MODULE_CLOSING;
    check(log == std::vector<Event>{
        {1, loaded, first, 1}, {2, loaded, first, 1},
        {2, closing, first, 1}, {1, closing, first, 1},
        {1, loaded, second, 0}, {2, loaded, second, 0},
        {2, closing, second, 0}, {1, closing, second, 0}},
        "Delivery order, failure isolation and load/unload pairing");
}
}

int main() {
    try {
        check_dispatch();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
