#include "hooks/xml_path.hpp"
#include "core/platform.hpp"
#include "hooks/preserve_thread_state.hpp"

#include <algorithm>
#include <atomic>
#include <stdexcept>

namespace rf {
namespace {
std::atomic<XmlPathDispatch*> dispatcher{};
constexpr std::size_t max_path_length = 32766;

std::wstring_view native_text(std::uintptr_t base, const void* value) {
    if (!value) return {};
    using ReadText = const wchar_t*(__thiscall*)(const void*);
    const auto text = reinterpret_cast<ReadText>(base + 0x61f0a0)(value);
    const auto length = *reinterpret_cast<const std::uint16_t*>(static_cast<const std::byte*>(value) + 8);
    return text ? std::wstring_view(text, length) : std::wstring_view{};
}

void redirect(safetyhook::Context& context) noexcept {
    const auto current = dispatcher.load(std::memory_order_acquire);
    if (!current) return;
    const PreserveThreadState preserve;
    try {
        const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        const auto source = *reinterpret_cast<const void* const*>(context.ebp + 0xc);
        const auto target = reinterpret_cast<void*>(context.edi);
        const auto replacement = current->resolve(native_text(base, source), native_text(base, target));
        if (replacement.empty()) return;
        // The native assignment owns a copy before locale probing starts.
        using AssignText = void*(__thiscall*)(void*, const wchar_t*);
        reinterpret_cast<AssignText>(base + 0x61dc60)(target, replacement.c_str());
    } catch (...) {
        runtime_event("xml_path: could not redirect native XML filename");
    }
}
}

XmlPathDispatch::~XmlPathDispatch() {
    if (attached_) dispatcher.store(nullptr, std::memory_order_release);
}

bool XmlPathDispatch::subscribe(std::string_view owner, RONModBaseResolveXmlPathV1Fn resolve) {
    if (attached_ || !resolve || std::ranges::any_of(subscribers_, [owner](const auto& subscriber) {
            return subscriber.owner == owner;
        })) return false;
    subscribers_.push_back({std::string(owner), resolve});
    return true;
}

void XmlPathDispatch::attach() {
    if (subscribers_.empty()) return;
    XmlPathDispatch* previous{};
    if (!dispatcher.compare_exchange_strong(previous, this, std::memory_order_release))
        throw std::logic_error("XML path dispatcher is already in use");
    attached_ = true;
}

std::wstring XmlPathDispatch::resolve(std::wstring_view logical, std::wstring_view resolved) const {
    if (logical.empty()) return {};
    std::wstring selected;
    RONModBaseXmlPathEventV1 event{sizeof(event), logical.data(), static_cast<std::uint32_t>(logical.size()),
        resolved.data(), static_cast<std::uint32_t>(resolved.size()), nullptr, nullptr};
    for (const auto& subscriber : subscribers_) {
        const wchar_t* proposal{};
        try { proposal = subscriber.resolve(&event); }
        catch (...) {
            runtime_event("xml_path: plugin callback failed");
            continue;
        }
        if (event.accepted_owner || !proposal) continue;
        const auto length = wcsnlen(proposal, max_path_length + 1);
        if (!length || length > max_path_length) continue;
        selected.assign(proposal, length);
        event.accepted_owner = subscriber.owner.c_str();
        event.accepted_path = selected.c_str();
    }
    return selected;
}

HookRequest XmlPathDispatch::plan() {
    return {"xml_resolved_path", 0x627c8a, {0xc6, 0x45, 0xfc, 0x00, 0x8d, 0x4d, 0xd4},
            HookKind::mid_hook, reinterpret_cast<void*>(redirect), nullptr, "xml_paths", "ronmodbase"};
}
}
