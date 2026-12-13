#include "hooks/xml_path.hpp"
#include "core/platform.hpp"
#include "hooks/preserve_thread_state.hpp"

#include <algorithm>
#include <atomic>
#include <format>
#include <stdexcept>

namespace rf {
namespace {
std::atomic<XmlPathDispatch*> dispatcher{};
constexpr std::size_t max_path_length = 32766;

std::wstring logical_key(std::wstring_view path) {
    if (path.empty() || path.size() > max_path_length) return {};
    std::wstring key(path);
    for (auto& ch : key) {
        if (ch >= L'A' && ch <= L'Z') ch += L'a' - L'A';
        else if (ch == L'\\') ch = L'/';
        else if (ch < 32 || ch >= 127 || ch == L':') return {};
    }
    if (key.starts_with(L"/") || !key.ends_with(L".xml") ||
        key.find(L"//") != std::wstring::npos || key.find(L"/./") != std::wstring::npos ||
        key.find(L"/../") != std::wstring::npos || key.starts_with(L"../")) return {};
    return key;
}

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

void exact_filename(safetyhook::Context& context) noexcept {
    const auto current = dispatcher.load(std::memory_order_acquire);
    if (!current || !context.eax) return;
    const PreserveThreadState preserve;
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    if (current->exact_source(native_text(base, reinterpret_cast<const void*>(context.edi)))) {
        // The displaced TEST and JZ take the original unsuffixed load path.
        context.eax = 0;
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

std::uint32_t XmlPathDispatch::claim(std::string_view owner, std::span<const RONModBaseXmlPathClaimV1> paths,
                                     RONModBaseXmlPathConflictV1* conflict,
                                     const std::function<std::uint32_t()>& reserve_hook) {
    using namespace std::filesystem;
    if (attached_ || owner.empty() || owner.size() >= sizeof(RONModBaseXmlPathConflictV1::owner) || paths.empty())
        return RONMODBASE_HOOK_GROUP_REFUSED;

    decltype(claims_) pending;
    for (std::size_t index = 0; index < paths.size(); ++index) {
        const auto& item = paths[index];
        if (!item.logical_path || !item.source_path) return RONMODBASE_HOOK_GROUP_REFUSED;
        const auto key = logical_key({item.logical_path, wcsnlen(item.logical_path, max_path_length + 1)});
        if (key.empty() || pending.contains(key)) return RONMODBASE_HOOK_GROUP_REFUSED;
        if (const auto found = claims_.find(key); found != claims_.end()) {
            if (conflict) {
                *conflict = {};
                conflict->candidate_index = static_cast<std::uint32_t>(index);
                found->second.owner.copy(conflict->owner, sizeof(conflict->owner) - 1);
            }
            try { runtime_event(std::format("XML claim: {} overlaps {} at {}", owner, found->second.owner, utf8(key))); }
            catch (...) {}
            return RONMODBASE_HOOK_GROUP_CONFLICT;
        }
        const auto source_length = wcsnlen(item.source_path, max_path_length + 1);
        if (!source_length || source_length > max_path_length) return RONMODBASE_HOOK_GROUP_REFUSED;
        const path source(std::wstring_view(item.source_path, source_length));
        if (!source.is_absolute() || _wcsicmp(source.extension().c_str(), L".xml") != 0)
            return RONMODBASE_HOOK_GROUP_REFUSED;
        const auto accepted = source.lexically_normal();
        Handle lock(CreateFileW(accepted.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        if (!lock || !GetFileInformationByHandle(lock.get(), &info) ||
            GetFileType(lock.get()) != FILE_TYPE_DISK ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
            (!info.nFileSizeLow && !info.nFileSizeHigh))
            return RONMODBASE_HOOK_GROUP_REFUSED;
        auto digest = file_handle_sha256(lock.get());
        if (item.expected_sha256 && digest != item.expected_sha256) return RONMODBASE_HOOK_GROUP_REFUSED;
        pending.emplace(key, Claim{std::string(owner), accepted.wstring(), std::move(digest), std::move(lock)});
    }
    const auto result = reserve_hook();
    if (result != RONMODBASE_HOOK_GROUP_OK) return result;
    claims_.merge(pending);
    return RONMODBASE_HOOK_GROUP_OK;
}

std::string XmlPathDispatch::fingerprint(std::string_view owner) const {
    std::string result;
    for (const auto& [logical, claim] : claims_) {
        if (claim.owner == owner) result += "xml-route:" + utf8(logical) + "=" + claim.digest + "\n";
    }
    return result;
}

bool XmlPathDispatch::exact_source(std::wstring_view path) const noexcept {
    return std::ranges::any_of(claims_, [path](const auto& entry) { return entry.second.source == path; });
}

void XmlPathDispatch::attach() {
    if (subscribers_.empty() && claims_.empty()) return;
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
    if (!claims_.empty()) {
        const auto route = claims_.find(logical_key(logical));
        if (route != claims_.end()) {
            selected = route->second.source;
            event.accepted_owner = route->second.owner.c_str();
            event.accepted_path = selected.c_str();
        }
    }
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

HookRequest XmlPathDispatch::exact_plan() {
    return {"xml_exact_path", 0x627cee, {0x85, 0xc0, 0x74, 0x7e, 0x66, 0x83, 0x38, 0x00},
            HookKind::mid_hook, reinterpret_cast<void*>(exact_filename), nullptr, "xml_paths", "ronmodbase"};
}
}
