
#include "context_dispatch.hpp"
#include "core/features.hpp"
#include "core/platform.hpp"
#include <algorithm>
#include <format>
#include <tuple>

namespace rf {
ContextDispatch::Subscription::Subscription(std::string_view owner, const RONModBaseContextSubscriptionV1& spec)
    : plugin(owner), id(spec.id), priority(spec.priority), user(spec.user), pre(spec.pre), post(spec.post) {}

void ContextDispatch::Subscription::report_failure(bool before) noexcept {
    auto& reported = before ? pre_failure : post_failure;
    if (reported.test_and_set(std::memory_order_relaxed)) return;
    try {
        runtime_event(std::format("Context callback {} failed: {}/{}", before ? "Pre" : "Post", plugin, id));
    } catch (...) {}
}

std::uint32_t ContextDispatch::subscribe(std::string_view owner, const RONModBaseContextSubscriptionV1* spec) {
    if (!spec || spec->size != sizeof(*spec) || !spec->id || !valid_feature_id(spec->id) || (!spec->pre && !spec->post))
        return RONMODBASE_CONTEXT_INVALID_ARGUMENT;
    std::scoped_lock lock(mutex_);
    for (const auto& entry : entries_)
        if (entry->plugin == owner && entry->id == spec->id) return RONMODBASE_CONTEXT_DUPLICATE_ID;
    entries_.push_back(std::make_shared<Subscription>(owner, *spec));
    return RONMODBASE_CONTEXT_OK;
}

void ContextDispatch::discard(std::string_view owner) {
    std::scoped_lock lock(mutex_);
    std::erase_if(entries_, [owner](const auto& entry) { return entry->plugin == owner; });
}

void ContextDispatch::publish() {
    auto enabled = std::make_shared<Snapshot>();
    for (const auto& entry : entries_) if (entry->enabled) enabled->push_back(entry);
    std::ranges::sort(*enabled, [](const auto& left, const auto& right) {
        return std::tie(left->priority, left->plugin, left->id) < std::tie(right->priority, right->plugin, right->id);
    });
    if (enabled->empty()) snapshot_.store(nullptr, std::memory_order_release);
    else snapshot_.store(std::move(enabled), std::memory_order_release);
}

void ContextDispatch::ready() {
    std::scoped_lock lock(mutex_);
    publish();
}

std::uint32_t ContextDispatch::set_enabled(std::string_view owner, std::string_view id, bool enabled) {
    if (!valid_feature_id(id)) return RONMODBASE_CONTEXT_INVALID_ARGUMENT;
    std::scoped_lock lock(mutex_);
    for (const auto& entry : entries_) {
        if (entry->plugin != owner || entry->id != id) continue;
        if (entry->enabled == enabled) return RONMODBASE_CONTEXT_OK;
        entry->enabled = enabled;
        try { publish(); }
        catch (...) {
            entry->enabled = !enabled;
            throw;
        }
        return RONMODBASE_CONTEXT_OK;
    }
    return RONMODBASE_CONTEXT_UNAVAILABLE;
}

void* ContextDispatch::begin(const char* mode) noexcept {
    const auto snapshot = snapshot_.load(std::memory_order_acquire);
    if (!snapshot) return nullptr;

    std::unique_ptr<Frame> frame;
    try {
        frame = std::make_unique<Frame>();
        frame->invocation = {sizeof(frame->invocation), mode, next_invocation_.fetch_add(1, std::memory_order_relaxed)};
        frame->pairs.reserve(snapshot->size());
        for (const auto& entry : *snapshot) frame->pairs.push_back({entry});
    } catch (...) {
        if (!allocation_failure_.test_and_set(std::memory_order_relaxed))
            runtime_event("Context callback delivery could not allocate a frame");
        return nullptr;
    }
    for (auto& pair : frame->pairs) {
        const auto& entry = pair.entry;
        try {
            pair.paired = !entry->pre || entry->pre(&frame->invocation, entry->user, &pair.state) == RONMODBASE_CONTEXT_OK;
        } catch (...) {}
        if (!pair.paired) entry->report_failure(true);
    }
    return frame.release();
}

void ContextDispatch::end(void* opaque, std::uint32_t completion) noexcept {
    std::unique_ptr<Frame> frame(static_cast<Frame*>(opaque));
    if (!frame) return;
    dispatch_post(frame->pairs, [&](const auto& pair) {
        const auto& entry = pair.entry;
        if (!pair.paired || !entry->post) return;
        try {
            if (entry->post(&frame->invocation, entry->user, pair.state, completion) == RONMODBASE_CONTEXT_OK) return;
        } catch (...) {}
        entry->report_failure(false);
    });
}
}
