
#pragma once

#include <RoNFixes/context_callbacks.h>
#include <windows.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace rf {

using ContextBegin = void* (__stdcall *)(const char* mode);
using ContextEnd = void (__stdcall *)(void* frame, std::uint32_t completion);
using BindContextDispatch = void (__stdcall *)(ContextBegin, ContextEnd);

// Delivery is always in reverse Pre order. The production context publisher
// observes only; a typed hook can additionally compose audited result changes.
template<class Pair, class Deliver>
void dispatch_post(const std::vector<Pair>& pairs, Deliver&& deliver) {
    for (auto it = pairs.rbegin(); it != pairs.rend(); ++it) deliver(*it);
}

template<class Result, class Pair, class Deliver>
Result dispatch_result(const std::vector<Pair>& pairs, Result original, Deliver&& deliver) {
    Result effective = original;
    dispatch_post(pairs, [&](const auto& pair) {
        try {
            if (std::optional<Result> proposal = deliver(pair, original, effective))
                effective = *proposal;
        } catch (...) {
            // The producer may propose a replacement only by returning it.
        }
    });
    return effective;
}

class ContextDispatch {
    struct Subscription {
        std::string plugin, id;
        std::int32_t priority;
        void* user;
        RONModBaseContextPreV1Fn pre;
        RONModBaseContextPostV1Fn post;
        bool enabled{true};
        std::atomic_flag pre_failure{}, post_failure{};

        Subscription(std::string_view owner, const RONModBaseContextSubscriptionV1& spec);
        void report_failure(bool before) noexcept;
    };
    using Entry = std::shared_ptr<Subscription>;
    using Snapshot = std::vector<Entry>;
    struct Pair { Entry entry; std::uintptr_t state{}; bool paired{}; };
    struct Frame {
        RONModBaseContextInvocationV1 invocation;
        std::vector<Pair> pairs;
    };

    std::mutex mutex_;
    Snapshot entries_;
    std::atomic<std::shared_ptr<const Snapshot>> snapshot_;
    std::atomic<std::uint64_t> next_invocation_{1};
    std::atomic_flag allocation_failure_{};

    void publish();
public:
    std::uint32_t subscribe(std::string_view owner, const RONModBaseContextSubscriptionV1* spec);
    void discard(std::string_view owner);
    void ready();
    std::uint32_t set_enabled(std::string_view owner, std::string_view id, bool enabled);
    void* begin(const char* mode) noexcept;
    static void end(void* frame, std::uint32_t completion) noexcept;
};

}
