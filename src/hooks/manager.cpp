
#include "manager.hpp"
#include "core/platform.hpp"
#include <Zydis/Zydis.h>
#include <windows.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <stdexcept>

namespace rf {
namespace {
constexpr std::size_t jump_size = 5;

bool readable_span(const void* address, std::size_t size, const void* allocation = nullptr) {
    auto p = reinterpret_cast<std::uintptr_t>(address);
    const auto end = p + size;
    if (end < p) return false;
    while (p < end) {
        MEMORY_BASIC_INFORMATION region{};
        if (!VirtualQuery(reinterpret_cast<const void*>(p), &region, sizeof(region)) ||
            region.State != MEM_COMMIT || region.Protect & (PAGE_GUARD | PAGE_NOACCESS) ||
            (allocation ? region.AllocationBase != allocation :
             !(region.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))))
            return false;
        const auto next = reinterpret_cast<std::uintptr_t>(region.BaseAddress) + region.RegionSize;
        if (next <= p) return false;
        p = next;
    }
    return true;
}

bool executable(const void* address, std::size_t size) { return readable_span(address, size); }

std::string hex_bytes(std::span<const std::uint8_t> bytes) {
    std::string result;
    for (auto byte : bytes) result += std::format("{:02X} ", byte);
    if (!result.empty()) result.pop_back();
    return result;
}

std::string reason(const safetyhook::InlineHook::Error& error) {
    using Error = safetyhook::InlineHook::Error;
    if (error.type == Error::BAD_ALLOCATION)
        return error.allocator_error == safetyhook::Allocator::Error::NO_MEMORY_IN_RANGE ? "no memory in range" : "memory allocation failed";
    if (error.type == Error::NOT_ENOUGH_SPACE) return "not enough space";
    return std::format("instruction error {} at 0x{:X}", static_cast<int>(error.type), reinterpret_cast<std::uintptr_t>(error.ip));
}

std::string reason(const safetyhook::MidHook::Error& error) {
    return error.type == safetyhook::MidHook::Error::BAD_INLINE_HOOK ? reason(error.inline_hook_error) : "stub allocation failed";
}

// The pinned allocator searches near the target. Above it, it tries free regions at their unaligned start, where
// VirtualAlloc fails, and skips them. Windows loads the game at a random low address, so sometimes nothing is free
// below it either and the start failed. In 32 bits every address is in reach, so let Windows choose a block
// and leave it in the allocator for the second attempt.
template<class Create> auto create_hook(Create create, const char* kind, const std::string& name) {
    const auto allocator = safetyhook::Allocator::global();
    auto result = create(allocator);
    if (!result) {
        const auto first = reason(result.error());
        if (auto block = allocator->allocate(0x8000)) {
            block->free();
            result = create(allocator);
        }
        if (!result) throw std::runtime_error(std::format("{} preparation failed: {}; {}; then {}", kind, name, first, reason(result.error())));
    }
    return std::move(*result);
}

struct InstructionSpan { std::size_t displaced{}, relocated{}; };

InstructionSpan decode_span(std::span<const std::uint8_t> expected) {
    ZydisDecoder decoder{};
    if (!ZYAN_SUCCESS(ZydisDecoderInit(&decoder, ZYDIS_MACHINE_MODE_LEGACY_32, ZYDIS_STACK_WIDTH_32)))
        throw std::runtime_error("Cannot initialize x86 decoder");
    InstructionSpan span;
    while (span.displaced < jump_size) {
        ZydisDecodedInstruction instruction{};
        if (!ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&decoder, nullptr,
                 expected.data() + span.displaced, expected.size() - span.displaced, &instruction)))
            throw std::runtime_error("Hook guard does not cover a complete x86 instruction");
        span.displaced += instruction.length;
        span.relocated += instruction.length;
        // The pinned x86 backend promotes these short branches in its trampoline.
        if (instruction.meta.branch_type == ZYDIS_BRANCH_TYPE_SHORT) {
            if (instruction.meta.category == ZYDIS_CATEGORY_COND_BR) span.relocated += 4;
            if (instruction.meta.category == ZYDIS_CATEGORY_UNCOND_BR) span.relocated += 3;
        }
    }
    return span;
}

std::uint32_t read_u32(const std::uint8_t* source) {
    std::uint32_t value{};
    std::memcpy(&value, source, sizeof(value));
    return value;
}

std::uintptr_t jump_target(const std::uint8_t* code, std::uintptr_t address) {
    if (code[0] != 0xe9) throw std::runtime_error("Expected a SafetyHook x86 near jump");
    return address + jump_size + read_u32(code + 1);
}

std::uintptr_t jump_target(const std::uint8_t* code) {
    return jump_target(code, reinterpret_cast<std::uintptr_t>(code));
}

const std::uint8_t* verify_inline_trampoline(const safetyhook::InlineHook& hook, const std::uint8_t* continuation,
                                            std::size_t relocated) {
    const auto& trampoline = hook.trampoline();
    if (trampoline.size() != relocated + 2 * jump_size)
        throw std::runtime_error("Unexpected SafetyHook inline trampoline size");
    const auto* epilogue = trampoline.data() + relocated;
    if (!executable(epilogue, 2 * jump_size) ||
        jump_target(epilogue) != reinterpret_cast<std::uintptr_t>(continuation) ||
        jump_target(epilogue + jump_size) != hook.destination_address())
        throw std::runtime_error("Unexpected SafetyHook inline trampoline");
    return epilogue + jump_size;
}

void verify_patch(std::span<const std::uint8_t> patch, const std::uint8_t* site,
                  std::size_t relocated, const auto& hook) {
    if (!std::ranges::all_of(patch.subspan(jump_size), [](auto byte) { return byte == 0x90; }))
        throw std::runtime_error("Unexpected SafetyHook patch padding");
    const auto entry = jump_target(patch.data(), reinterpret_cast<std::uintptr_t>(site));
    const auto* epilogue = reinterpret_cast<const std::uint8_t*>(entry - jump_size);
    if (!executable(epilogue, 2 * jump_size) ||
        jump_target(epilogue) != reinterpret_cast<std::uintptr_t>(site + patch.size()))
        throw std::runtime_error("Unexpected SafetyHook continuation");
    if constexpr (std::is_same_v<std::decay_t<decltype(hook)>, safetyhook::InlineHook>) {
        if (entry != reinterpret_cast<std::uintptr_t>(verify_inline_trampoline(hook, site + patch.size(), relocated)))
            throw std::runtime_error("Unexpected SafetyHook inline target");
    } else {
        // MidHook exposes neither its stub nor its trampoline. Validate the
        // two pointer slots used by the pinned Win32 stub.
        constexpr std::size_t stub_size = 171, callback_slot = 163, trampoline_slot = 167;
        const auto* stub = reinterpret_cast<const std::uint8_t*>(jump_target(epilogue + jump_size));
        if (!executable(stub, stub_size) || stub[0] != 0xff || stub[1] != 0x35 ||
            read_u32(stub + 2) != reinterpret_cast<std::uintptr_t>(stub + trampoline_slot) ||
            stub[0x57] != 0xff || stub[0x58] != 0x15 ||
            read_u32(stub + 0x59) != reinterpret_cast<std::uintptr_t>(stub + callback_slot) ||
            read_u32(stub + callback_slot) != reinterpret_cast<std::uintptr_t>(hook.destination()) ||
            read_u32(stub + trampoline_slot) + relocated + jump_size != entry)
            throw std::runtime_error("Unexpected SafetyHook mid-hook target");
    }
}

std::string overlap_span(std::uint32_t a, std::size_t an, std::uint32_t b, std::size_t bn) {
    return std::format("; overlap RVA [0x{:X}, 0x{:X})", std::max(a, b),
                       std::min(static_cast<std::uint64_t>(a) + an, static_cast<std::uint64_t>(b) + bn));
}
}

HookManager::~HookManager() {
    try {
        while (!installed_.empty())
            if (!remove(installed_.back().range.module)) std::terminate();
    } catch (...) { std::terminate(); }
}

bool ranges_overlap(std::uint32_t a, std::size_t an, std::uint32_t b, std::size_t bn) {
    return an && bn && static_cast<std::uint64_t>(a) < static_cast<std::uint64_t>(b) + bn &&
           static_cast<std::uint64_t>(b) < static_cast<std::uint64_t>(a) + an;
}

bool compatible_byte_guards(std::uint32_t a, std::span<const std::uint8_t> first,
                            std::uint32_t b, std::span<const std::uint8_t> second) {
    if (!ranges_overlap(a, first.size(), b, second.size())) return true;
    const auto start = std::max(a, b);
    const auto end = std::min(static_cast<std::uint64_t>(a) + first.size(),
                              static_cast<std::uint64_t>(b) + second.size());
    const auto overlap = first.subspan(start - a, static_cast<std::size_t>(end - start));
    return std::ranges::equal(overlap, second.subspan(start - b, overlap.size()));
}

void HookManager::validate(std::span<const HookRequest> requests) const {
    validate(requests, {});
}

void HookManager::validate(std::span<const HookRequest> requests, std::string_view transaction) const {
    const auto location = [&](std::string_view name, std::string_view feature_id, std::uint32_t rva,
                              std::string_view owner) {
        const auto identity = owner.empty() || owner == feature_id ? std::string(feature_id)
                            : std::format("{}/{}", owner, feature_id);
        return std::format("{} [{}] {} at RVA 0x{:X}", binary_name_,
                           identity.empty() ? "unattributed" : identity, name, rva);
    };
    const auto request_location = [&](const HookRequest& request) {
        const auto feature = request.feature_id.empty() ? transaction : std::string_view(request.feature_id);
        return location(request.name, feature, request.rva, request.owner);
    };
    for (std::size_t i = 0; i < requests.size(); ++i) {
        const auto& request = requests[i];
        if (request.original_out && (request.kind != HookKind::inline_hook || *request.original_out))
            throw std::runtime_error("Invalid original trampoline receiver: " + request_location(request));
        const bool raw = request.kind == HookKind::bytes;
        const bool guard = request.kind == HookKind::guard;
        const bool valid_bytes = !request.expected.empty() && request.expected.size() == request.replacement.size() &&
                                 !request.destination;
        const bool valid_hook = request.expected.size() >= jump_size && request.destination && request.replacement.empty();
        const bool valid_guard = !request.expected.empty() && request.replacement.empty() && !request.destination;
        const bool valid_contract = guard ? valid_guard : (raw ? valid_bytes : valid_hook);
        if (!valid_contract ||
            request.rva > size_ || request.expected.size() > size_ - request.rva)
            throw std::runtime_error("Invalid hook contract: " + request_location(request));
        for (const auto& other : requests.first(i)) {
            if (request.original_out && request.original_out == other.original_out)
                throw std::runtime_error("Original trampoline receiver shared by " + request_location(other) + " and " + request_location(request));
            if (ranges_overlap(request.rva, request.expected.size(), other.rva, other.expected.size()) &&
                !(guard && request.allow_sharing && other.kind == HookKind::guard && other.allow_sharing &&
                  compatible_byte_guards(request.rva, request.expected, other.rva, other.expected)))
                throw std::runtime_error("Overlapping requested hook contracts: " + request_location(other) + " and " + request_location(request) +
                    overlap_span(request.rva, request.expected.size(), other.rva, other.expected.size()));
        }
        for (const auto& previous : installed_) {
            const auto& range = previous.range;
            if (ranges_overlap(request.rva, request.expected.size(), range.start, range.length) &&
                !(guard && request.allow_sharing && range.kind == HookKind::guard && previous.allow_sharing &&
                  compatible_byte_guards(request.rva, request.expected, range.start, previous.expected)))
                throw std::runtime_error("Hook conflicts with installed hook: " + request_location(request) + " and " +
                    location(range.site, range.feature_id, range.start, range.owner == range.module ? "" : range.owner) +
                    overlap_span(request.rva, request.expected.size(), range.start, range.length));
        }
        auto* site = base_ + request.rva;
        if (!readable_span(site, request.expected.size(), (raw || guard) ? base_ : nullptr))
            throw std::runtime_error("Hook target is outside committed memory of the required kind: " + request_location(request));
        if (std::memcmp(site, request.expected.data(), request.expected.size()))
            throw std::runtime_error("Instruction bytes differ: " + request_location(request) +
                "; expected=" + hex_bytes(request.expected) + "; found=" + hex_bytes({site, request.expected.size()}));
    }
}

void HookManager::prepare(std::string_view module, std::span<const HookRequest> requests) {
    prepare(module, requests, false);
}

void HookManager::prepare(std::string_view module, std::span<const HookRequest> requests, bool additional) {
    if (!prepared_.empty() || (!additional && has_group(module)))
        throw std::runtime_error("Hook group already prepared or installed");
    validate(requests, module);
    std::vector<Installed> prepared;
    prepared.reserve(requests.size());
    for (const auto& request : requests) {
        auto* site = base_ + request.rva;
        const bool raw = request.kind == HookKind::bytes;
        const bool guard = request.kind == HookKind::guard;
        const auto span = guard ? InstructionSpan{} :
            (raw ? InstructionSpan{request.expected.size(), 0} : decode_span(request.expected));
        Installed item{{std::string(module), request.rva, static_cast<std::uint32_t>(request.expected.size()),
                        request.name, request.feature_id.empty() ? std::string(module) : request.feature_id,
                        request.owner.empty() ? std::string(module) : request.owner, request.kind,
                        static_cast<std::uint32_t>(span.displaced)},
                       {}, request.original_out, request.expected};
        const auto checked_size = guard ? request.expected.size() : span.displaced;
        item.patch.resize(checked_size);
        item.observed.resize(checked_size);
        item.last_foreign.resize(checked_size);
        if (guard) {
            item.allow_sharing = request.allow_sharing;
            item.patch = request.expected;
            item.patch_owned = true;
            prepared.push_back(std::move(item));
            continue;
        }
        if (raw) {
            item.patch = request.replacement;
            item.patch_owned = true;
            SYSTEM_INFO system{};
            GetSystemInfo(&system);
            // VirtualProtect returns the old protection of the first page only.
            for (std::size_t offset = 0; offset < span.displaced;) {
                auto* address = site + offset;
                const auto page_room = system.dwPageSize - reinterpret_cast<std::uintptr_t>(address) % system.dwPageSize;
                const auto length = std::min<std::size_t>(span.displaced - offset, page_room);
                item.pages.push_back({address, length});
                offset += length;
            }
            prepared.push_back(std::move(item));
            continue;
        }
        if (span.displaced >= size_ - request.rva || !executable(site + span.displaced, 1))
            throw std::runtime_error("Hook continuation is outside executable image memory: " + request.name);
        Hook hook;
        if (request.kind == HookKind::inline_hook) {
            hook = create_hook([&](const auto& allocator) {
                return safetyhook::InlineHook::create(allocator, site, request.destination, safetyhook::InlineHook::StartDisabled);
            }, "InlineHook", request.name);
        } else {
            hook = create_hook([&](const auto& allocator) {
                return safetyhook::MidHook::create(allocator, site, reinterpret_cast<safetyhook::MidHookFn>(request.destination),
                                                   safetyhook::MidHook::StartDisabled);
            }, "MidHook", request.name);
        }
        const auto& saved = std::visit([](const auto& h) -> const auto& { return h.original_bytes(); }, hook);
        if (saved.size() != span.displaced || !std::equal(saved.begin(), saved.end(), request.expected.begin()))
            throw std::runtime_error("Trampoline differs from audited bytes: " + request.name);
        if (const auto* entry = std::get_if<safetyhook::InlineHook>(&hook)) {
            const auto* target = verify_inline_trampoline(*entry, site + span.displaced, span.relocated);
            auto& patch = item.patch;
            std::ranges::fill(patch, std::uint8_t{0x90});
            patch[0] = 0xe9;
            const auto rel32 = reinterpret_cast<std::uintptr_t>(target) - reinterpret_cast<std::uintptr_t>(site) - jump_size;
            std::memcpy(patch.data() + 1, &rel32, sizeof(rel32));
            item.patch_owned = true;
        }
        item.hook = std::move(hook);
        prepared.push_back(std::move(item));
    }
    // Allocate before enabling so failure cannot strand live hooks outside ownership.
    installed_.reserve(installed_.size() + prepared.size());
    prepared_ = std::move(prepared);
}

void HookManager::activate() { activate(std::numeric_limits<std::size_t>::max()); }

bool HookManager::write_bytes(Installed& item, std::span<const std::uint8_t> bytes) noexcept {
    std::size_t writable = 0;
    for (auto& page : item.pages) {
        MEMORY_BASIC_INFORMATION region{};
        if (!VirtualQuery(page.address, &region, sizeof(region))) break;
        constexpr DWORD execute = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        const DWORD protection = region.Protect & execute ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE;
        if (!VirtualProtect(page.address, page.length, protection, &page.protection)) break;
        ++writable;
    }
    const bool ready = writable == item.pages.size();
    if (ready) std::memcpy(item.pages.front().address, bytes.data(), bytes.size());
    while (writable) {
        auto& page = item.pages[--writable];
        DWORD previous{};
        if (!VirtualProtect(page.address, page.length, page.protection, &previous)) std::terminate();
    }
    return ready;
}

bool HookManager::restore(Installed& item) {
    if (item.range.kind == HookKind::guard) return true;
    if (item.hook)
        return std::visit([](auto& h) { return static_cast<bool>(h.disable()); }, *item.hook);
    return write_bytes(item, item.expected);
}

void HookManager::activate(std::size_t fail_index) {
    auto prepared = std::move(prepared_);
    prepared_.clear();
    for (auto& item : prepared)
        if (item.original_out)
            *item.original_out = reinterpret_cast<void*>(std::get<safetyhook::InlineHook>(*item.hook).trampoline().address());
    std::size_t enabled = 0;
    try {
        for (std::size_t i = 0; i < prepared.size(); ++i) {
            if (i == fail_index) throw std::runtime_error("Injected activation failure (test)");
            auto& item = prepared[i];
            auto* site = base_ + item.range.start;
            if (!readable_span(site, item.expected.size(), item.hook ? nullptr : base_) ||
                std::memcmp(site, item.expected.data(), item.expected.size()))
                throw std::runtime_error("Live bytes changed before hook activation: " + binary_name_ + "/" + item.range.site);
            const bool guard = item.range.kind == HookKind::guard;
            const bool activated = guard || (item.hook
                ? std::visit([](auto& h) { return static_cast<bool>(h.enable()); }, *item.hook)
                : write_bytes(item, item.patch));
            if (!activated)
                throw std::runtime_error("Hook activation failed: " + item.range.site);
            ++enabled;
            if (item.hook) {
                const auto span = decode_span(item.expected);
                std::copy_n(site, span.displaced, item.observed.begin());
                std::visit([&](const auto& hook) {
                    verify_patch(item.observed, site, span.relocated, hook);
                }, *item.hook);
                if (!item.patch_owned) {
                    std::ranges::copy(item.observed, item.patch.begin());
                    item.patch_owned = true;
                }
            }
            if (!intact(item)) throw std::runtime_error("Patch bytes changed after hook activation: " + item.range.site);
            if (!guard && !FlushInstructionCache(GetCurrentProcess(), site, item.range.displaced))
                throw std::runtime_error("Hook activation cache flush failed: " + item.range.site);
        }
    } catch (...) {
        while (enabled) {
            auto& item = prepared[--enabled];
            if (!item.patch_owned || !intact(item)) {
                // Writing saved original bytes here could overwrite another
                // writer. The containing process cannot safely be released.
                runtime_event("ERROR: cannot verify hook ownership for rollback");
                std::terminate();
            }
            if (!restore(item)) std::terminate();
            if (std::memcmp(base_ + item.range.start, item.expected.data(), item.range.displaced)) std::terminate();
        }
        if (!FlushInstructionCache(GetCurrentProcess(), nullptr, 0)) std::terminate();
        for (auto& item : prepared) if (item.original_out) *item.original_out = nullptr;
        throw;
    }
    for (auto& item : prepared) installed_.push_back(std::move(item));
}

void HookManager::install(std::string_view module, std::span<const HookRequest> requests) {
    prepare(module, requests);
    activate();
}

void HookManager::install_additional(std::string_view module, std::span<const HookRequest> requests) {
    prepare(module, requests, true);
    activate();
}

#ifdef RONFIXES_TESTING
void HookManager::install_test_failure(std::string_view module, std::span<const HookRequest> requests, std::size_t fail_index) {
    prepare(module, requests);
    activate(fail_index);
}
#endif

bool HookManager::rewrite_byte_group(std::string_view module, std::string_view feature_id,
                                     std::span<const HookRequest> requests) {
    return rewrite_byte_group(module, feature_id, requests, std::numeric_limits<std::size_t>::max());
}

#ifdef RONFIXES_TESTING
bool HookManager::rewrite_byte_group_test_failure(std::string_view module, std::string_view feature_id,
    std::span<const HookRequest> requests, std::size_t fail_index) {
    return rewrite_byte_group(module, feature_id, requests, fail_index);
}
#endif

bool HookManager::rewrite_byte_group(std::string_view module, std::string_view feature_id,
                                     std::span<const HookRequest> requests, std::size_t fail_index) {
    if (module.empty() || feature_id.empty() || requests.empty() || !prepared_.empty()) return false;
    const auto belongs = [&](const Installed& item) {
        return item.range.module == module && item.range.feature_id == feature_id;
    };
    if (static_cast<std::size_t>(std::ranges::count_if(installed_, belongs)) != requests.size()) return false;

    // The audited layout switch has 203 spans. Its late load phases must not allocate scratch memory.
    std::array<Installed*, 256> direct_targets;
    std::vector<Installed*> large_group;
    std::span<Installed*> targets;
    if (requests.size() <= direct_targets.size()) {
        targets = std::span(direct_targets).first(requests.size());
    } else {
        large_group.resize(requests.size());
        targets = large_group;
    }
    std::size_t count{};
    for (const auto& request : requests) {
        const auto item = std::ranges::find_if(installed_, [&](const auto& current) {
            return belongs(current) && current.range.start == request.rva;
        });
        if (item == installed_.end() || item->range.kind != HookKind::bytes || request.kind != HookKind::bytes ||
            item->range.site != request.name || item->range.owner != request.owner ||
            item->range.feature_id != request.feature_id || request.destination || request.original_out ||
            item->patch != request.expected || request.replacement.size() != item->patch.size() ||
            !intact(*item)) return false;
        const auto seen = targets.first(count);
        if (std::ranges::find(seen, &*item) != seen.end()) return false;
        targets[count++] = &*item;
    }

    // Keep ownership and the previous rollback bytes until the complete replacement succeeds.
    const auto matches = [&](const Installed& item, std::span<const std::uint8_t> bytes) {
        const auto* site = base_ + item.range.start;
        return readable_span(site, bytes.size(), base_) && !std::memcmp(site, bytes.data(), bytes.size());
    };
    const auto flush = [] { return FlushInstructionCache(GetCurrentProcess(), nullptr, 0) != FALSE; };
    std::size_t applied{};
    bool verified = true;
    while (applied < targets.size()) {
        auto& item = *targets[applied];
        const auto& request = requests[applied];
        if (applied == fail_index || !matches(item, item.patch)) break;
        if (request.replacement != item.patch && !write_bytes(item, request.replacement)) break;
        ++applied;
        verified = matches(item, request.replacement);
        if (!verified) break;
    }
    if (applied == targets.size() && verified && flush()) {
        for (std::size_t i = 0; i < targets.size(); ++i)
            std::ranges::copy(requests[i].replacement, targets[i]->patch.begin());
        return true;
    }

    const auto wrote = applied != 0;
    while (applied) {
        const auto index = --applied;
        auto& item = *targets[index];
        const auto& replacement = requests[index].replacement;
        if (replacement == item.patch) continue;
        if (!matches(item, replacement) || !write_bytes(item, item.patch) || !matches(item, item.patch))
            std::terminate();
    }
    if (wrote && !flush()) std::terminate();
    return false;
}

bool HookManager::has_group(std::string_view module) const {
    return std::ranges::any_of(installed_, [&](const auto& item) { return item.range.module == module; });
}

std::vector<HookRange> HookManager::overlapping(std::uint32_t rva, std::uint32_t length) const {
    std::vector<HookRange> matches;
    for (const auto& item : installed_)
        if (ranges_overlap(rva, length, item.range.start, item.range.length)) matches.push_back(item.range);
    return matches;
}

bool HookManager::intact(Installed& item) noexcept {
    const auto& expected = item.patch;
    auto& found = item.observed;
    SIZE_T count{};
    const bool readable = ReadProcessMemory(GetCurrentProcess(), base_ + item.range.start,
        found.data(), expected.size(), &count) && count == expected.size();
    if (readable && expected == found) {
        item.foreign_seen = false;
        return true;
    }
    if (!item.foreign_seen || item.foreign_readable != readable || (readable && item.last_foreign != found)) {
        item.foreign_seen = true;
        item.foreign_readable = readable;
        if (readable) std::ranges::copy(found, item.last_foreign.begin());
        try {
            SYSTEMTIME now{};
            GetLocalTime(&now);
            runtime_event(std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}.{:03} ERROR native hook changed: {} [{} / {}] {} RVA 0x{:X}; expected={}; found={}",
                now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds,
                binary_name_, item.range.owner, item.range.feature_id, item.range.site, item.range.start,
                hex_bytes(expected), readable ? hex_bytes(std::span(found).first(count)) : "unreadable"));
        } catch (...) {}
    }
    return false;
}

std::uint32_t HookManager::recheck() noexcept {
    std::uint32_t conflicts = 0;
    for (auto& item : installed_) if (!intact(item)) ++conflicts;
    return conflicts;
}

bool HookManager::remove(std::string_view module) {
    if (!has_group(module)) return false;
    // Refuse the whole rollback before touching any site if ownership was lost.
    bool safe = true;
    for (auto& item : installed_) if (item.range.module == module && !intact(item)) safe = false;
    if (!safe) return false;
    for (auto it = installed_.rbegin(); it != installed_.rend(); ++it) if (it->range.module == module) {
        if (!intact(*it)) return false;
        if (!restore(*it))
            throw std::runtime_error("Hook rollback failed");
        if (std::memcmp(base_ + it->range.start, it->expected.data(), it->range.displaced))
            throw std::runtime_error("Restored code mismatch");
        if (it->original_out) *it->original_out = nullptr;
    }
    if (!FlushInstructionCache(GetCurrentProcess(), nullptr, 0)) throw std::runtime_error("Rollback cache flush failed");
    std::erase_if(installed_, [&](const auto& item) { return item.range.module == module; });
    return true;
}
}
