#include "hooks/context_dispatch.hpp"
#include "hooks/manager.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Event {
    int number;
    std::string_view mode;
    std::uint64_t invocation;
    std::uint32_t completion;
    bool operator==(const Event&) const = default;
};

struct Consumer {
    std::vector<Event>& log;
    int number;
    bool fail_pre{};
    bool fail_post{};
    bool post_only{};
    DWORD thread{GetCurrentThreadId()};
};

std::uint32_t __stdcall pre(const RONModBaseContextInvocationV1* invocation, void* user,
                            std::uintptr_t* state) {
    auto& consumer = *static_cast<Consumer*>(user);
    if (consumer.thread != GetCurrentThreadId() || invocation->size != sizeof(*invocation) ||
        !invocation->invocation || *state)
        return RONMODBASE_CONTEXT_INTERNAL_ERROR;
    *state = static_cast<std::uintptr_t>(invocation->invocation) * 100 + consumer.number;
    consumer.log.push_back({consumer.number, invocation->mode, invocation->invocation, 0});
    return consumer.fail_pre ? RONMODBASE_CONTEXT_INTERNAL_ERROR : RONMODBASE_CONTEXT_OK;
}

std::uint32_t __stdcall post(const RONModBaseContextInvocationV1* invocation, void* user,
                             std::uintptr_t state, std::uint32_t completion) {
    auto& consumer = *static_cast<Consumer*>(user);
    const auto expected = consumer.post_only ? 0u :
        static_cast<std::uintptr_t>(invocation->invocation) * 100 + consumer.number;
    if (consumer.thread != GetCurrentThreadId() || state != expected)
        return RONMODBASE_CONTEXT_INTERNAL_ERROR;
    consumer.log.push_back({-consumer.number, invocation->mode, invocation->invocation, completion});
    if (consumer.fail_post) throw std::runtime_error("test callback failure");
    return RONMODBASE_CONTEXT_OK;
}

void subscribe(rf::ContextDispatch& dispatcher, const char* plugin, const char* id,
               std::int32_t priority, Consumer& user) {
    const RONModBaseContextSubscriptionV1 spec{
        sizeof(spec), id, priority, &user, user.post_only ? nullptr : pre, post};
    check(dispatcher.subscribe(plugin, &spec) == RONMODBASE_CONTEXT_OK, "Subscription accepted");
    check(dispatcher.subscribe(plugin, &spec) == RONMODBASE_CONTEXT_DUPLICATE_ID, "Duplicate rejected");
}

void test_context_dispatch() {
    std::vector<Event> log;
    Consumer first{log, 1};
    Consumer second{log, 2, false, true};
    Consumer failing{log, 3, true};
    Consumer post_only{log, 4, false, false, true};
    Consumer discarded{log, 5};
    rf::ContextDispatch dispatcher;
    subscribe(dispatcher, "plugin_z", "shared_id", 0, second);
    subscribe(dispatcher, "plugin_a", "shared_id", 0, first);
    subscribe(dispatcher, "plugin_z", "earliest", -1, failing);
    subscribe(dispatcher, "plugin_z", "post_only", -1, post_only);
    subscribe(dispatcher, "plugin_discarded", "unused", -2, discarded);
    dispatcher.discard("plugin_discarded");
    check(dispatcher.begin("before_bootstrap") == nullptr, "Staged callbacks are dormant");
    dispatcher.ready();

    void* outer = dispatcher.begin("campaign");
    check(outer && log.size() == 3, "All eligible Pre callbacks ran");
    const auto outer_id = log.front().invocation;
    check(dispatcher.set_enabled("plugin_z", "shared_id", false) == RONMODBASE_CONTEXT_OK,
          "Owner can disable its own callback");
    check(dispatcher.set_enabled("unrelated", "shared_id", true) == RONMODBASE_CONTEXT_UNAVAILABLE,
          "An unrelated owner cannot toggle the callback");
    void* nested = dispatcher.begin("replay");
    check(nested && log.size() == 5, "New snapshot excludes disabled callback");
    const auto inner_id = log.back().invocation;
    check(inner_id && inner_id != outer_id, "Nested invocation has its own identity");
    rf::ContextDispatch::end(nested, RONMODBASE_CONTEXT_CPP_UNWIND);
    rf::ContextDispatch::end(outer, RONMODBASE_CONTEXT_RETURNED);

    const std::vector<Event> expected{
        {3, "campaign", outer_id, 0}, {1, "campaign", outer_id, 0}, {2, "campaign", outer_id, 0},
        {3, "replay", inner_id, 0}, {1, "replay", inner_id, 0},
        {-1, "replay", inner_id, RONMODBASE_CONTEXT_CPP_UNWIND},
        {-4, "replay", inner_id, RONMODBASE_CONTEXT_CPP_UNWIND},
        {-2, "campaign", outer_id, RONMODBASE_CONTEXT_RETURNED},
        {-1, "campaign", outer_id, RONMODBASE_CONTEXT_RETURNED},
        {-4, "campaign", outer_id, RONMODBASE_CONTEXT_RETURNED},
    };
    check(log == expected, "Order, state, nested completion, and callback failure isolation");

    check(dispatcher.set_enabled("plugin_z", "shared_id", true) == RONMODBASE_CONTEXT_OK,
          "Owner can re-enable callback");
    log.clear();
    void* reenabled = dispatcher.begin("editor");
    check(reenabled && log.size() == 3 && log.back().number == 2, "Next call includes re-enabled callback");
    rf::ContextDispatch::end(reenabled, RONMODBASE_CONTEXT_RETURNED);
}

void* original;
std::vector<int> proposals{1, 2, 3};
bool saw_original{}, saw_replacement{}, later_callback{};

int WINAPI detour() {
    const auto result = reinterpret_cast<int (WINAPI*)()>(original)();
    return rf::dispatch_result(proposals, result, [](int proposal, int native, int effective) -> std::optional<int> {
        switch (proposal) {
        case 3:
            saw_original = native == 7 && effective == 7;
            return effective + 4;
        case 2:
            saw_replacement = native == 7 && effective == 11;
            throw std::runtime_error("Rejected proposal");
        case 1:
            later_callback = native == 7 && effective == 11;
            return effective * 2;
        default:
            return std::nullopt;
        }
    });
}

void test_typed_result() {
    const auto code = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 4096,
        MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    check(code != nullptr, "Fixture allocation");
    struct Allocation {
        void* address;
        ~Allocation() { VirtualFree(address, 0, MEM_RELEASE); }
    } memory{code};
    std::uint32_t calls = 0;
    const auto counter = reinterpret_cast<std::uintptr_t>(&calls);
    static_assert(sizeof(counter) == 4);
    // inc dword ptr [calls]; mov eax, 7; ret
    std::array<std::uint8_t, 12> instructions{0xff, 0x05, 0, 0, 0, 0, 0xb8, 7, 0, 0, 0, 0xc3};
    std::memcpy(instructions.data() + 2, &counter, sizeof(counter));
    std::memcpy(code, instructions.data(), instructions.size());
    check(FlushInstructionCache(GetCurrentProcess(), code, instructions.size()) != FALSE, "Fixture cache flush");
    const auto call = reinterpret_cast<int (WINAPI*)()>(code);
    check(call() == 7 && calls == 1, "Unhooked fixture returns native value");
    calls = 0;
    rf::HookManager manager(code, 4096, "typed-result-fixture");
    const rf::HookRequest request{"result", 0, std::vector<std::uint8_t>(instructions.begin(), instructions.end()),
        rf::HookKind::inline_hook,
        reinterpret_cast<void*>(detour), &original, "typed_result"};
    manager.install("shared_result", std::span(&request, 1));
    check(call() == 22 && calls == 1, "Result composed through one physical hook and one original call");
    check(saw_original && saw_replacement && later_callback, "Post sees original and retained effective result");
    check(manager.remove("shared_result") && !original && call() == 7 && calls == 2, "Fixture original restored");
}
}

int main() {
    try {
        test_context_dispatch();
        test_typed_result();
        std::cout << "PASS: paired context callbacks and typed Win32 hook result\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
