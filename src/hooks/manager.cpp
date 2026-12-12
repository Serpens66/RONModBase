#include "manager.hpp"
#include <windows.h>
#include <algorithm>
#include <cstring>
#include <format>
#include <stdexcept>
namespace rf {
HookManager::~HookManager() {
    try { while(!installed_.empty()) remove(installed_.back().range.module); }
    catch(...) { std::terminate(); }
}
bool ranges_overlap(std::uint32_t a,std::size_t an,std::uint32_t b,std::size_t bn) {
    return static_cast<std::uint64_t>(a)<static_cast<std::uint64_t>(b)+bn && static_cast<std::uint64_t>(b)<static_cast<std::uint64_t>(a)+an;
}
static void check_memory(void* address,std::size_t size) {
    auto p=static_cast<std::uint8_t*>(address); auto end=p+size;
    while (p<end) {
        MEMORY_BASIC_INFORMATION region{};
        if (!VirtualQuery(p,&region,sizeof(region)) || region.State!=MEM_COMMIT || region.Protect&(PAGE_GUARD|PAGE_NOACCESS)
            || !(region.Protect&(PAGE_EXECUTE|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY))) throw std::runtime_error("Hook target is not committed executable memory");
        auto next=static_cast<std::uint8_t*>(region.BaseAddress)+region.RegionSize;
        if(next<=p) throw std::runtime_error("Invalid memory region"); p=next;
    }
}
void HookManager::validate(std::span<const HookRequest> requests) const {
    validate(requests, {});
}
void HookManager::validate(std::span<const HookRequest> requests, std::string_view transaction) const {
    const auto location = [&](std::string_view name, std::string_view feature_id, std::uint32_t rva) {
        return std::format("{} [{}] {} at RVA 0x{:X}", binary_name_,
                           feature_id.empty() ? std::string_view("unattributed") : feature_id, name, rva);
    };
    const auto request_location = [&](const HookRequest& request) {
        const auto feature = request.feature_id.empty() ? transaction : std::string_view(request.feature_id);
        return location(request.name, feature, request.rva);
    };
    for(std::size_t i=0;i<requests.size();++i) {
        const auto& request=requests[i];
        if(request.original_out && (request.kind!=HookKind::inline_hook || *request.original_out))
            throw std::runtime_error("Invalid original trampoline receiver: "+request_location(request));
        if(request.expected.size()<5 || !request.destination || request.rva>size_ || request.expected.size()>size_-request.rva)
            throw std::runtime_error("Invalid hook contract: "+request_location(request));
        for (std::size_t j = 0; j < i; ++j) {
            const auto& other = requests[j];
            // Both slots can look empty at validation time, but the second write
            // would replace the first hook's original call target during activation.
            if (request.original_out && request.original_out == other.original_out) {
                throw std::runtime_error("Original trampoline receiver shared by " + request_location(other) + " and " + request_location(request));
            }
            if (ranges_overlap(request.rva, request.expected.size(), other.rva, other.expected.size())) {
                throw std::runtime_error("Overlapping requested hook contracts: " + request_location(other) + " and " + request_location(request));
            }
        }
        for(const auto& previous:installed_) {
            const auto& range = previous.range;
            if(ranges_overlap(request.rva,request.expected.size(),range.start,range.length))
                throw std::runtime_error("Hook conflicts with installed hook: " + request_location(request) + " and "
                                         + location(range.site,range.feature_id,range.start));
        }
        try {
            check_memory(base_+request.rva,request.expected.size());
        } catch(const std::runtime_error& error) {
            throw std::runtime_error(std::string(error.what()) + ": " + request_location(request));
        }
        if(std::memcmp(base_+request.rva,request.expected.data(),request.expected.size()))
            throw std::runtime_error("Instruction bytes differ: "+request_location(request));
    }
}
void HookManager::install(std::string_view module,std::span<const HookRequest> requests) {
    install_impl(module,requests,std::numeric_limits<std::size_t>::max());
}
#ifdef RONFIXES_TESTING
void HookManager::install_test_failure(std::string_view module,std::span<const HookRequest> requests,std::size_t fail_index) { install_impl(module,requests,fail_index); }
#endif
void HookManager::install_impl(std::string_view module,std::span<const HookRequest> requests,std::size_t fail_index) {
    if(std::any_of(installed_.begin(),installed_.end(),[&](const auto& item){ return item.range.module==module; })) throw std::runtime_error("Module already installed");
    validate(requests,module);
    std::vector<Installed> prepared; prepared.reserve(requests.size());
    for(const auto& request:requests) {
        Hook hook;
        if(request.kind==HookKind::inline_hook) {
            auto result=safetyhook::InlineHook::create(base_+request.rva,request.destination,safetyhook::InlineHook::StartDisabled);
            if(!result) throw std::runtime_error("InlineHook preparation failed: "+request.name);
            hook=std::move(*result);
        } else {
            auto result=safetyhook::MidHook::create(base_+request.rva,reinterpret_cast<safetyhook::MidHookFn>(request.destination),safetyhook::MidHook::StartDisabled);
            if(!result) throw std::runtime_error("MidHook preparation failed: "+request.name);
            hook=std::move(*result);
        }
        auto actual=std::visit([](auto& h){ return h.original_bytes().size(); },hook);
        if(actual>request.expected.size()) throw std::runtime_error("Trampoline exceeds audited bytes: "+request.name);
        prepared.push_back({{std::string(module), request.rva, static_cast<std::uint32_t>(request.expected.size()),
                             request.name, request.feature_id.empty() ? std::string(module) : request.feature_id},
                            std::move(hook), request.original_out});
    }
    // Reserve before enabling: allocation failure must not strand live hooks outside ownership.
    installed_.reserve(installed_.size()+prepared.size());
    for(auto& item:prepared) if(item.original_out) *item.original_out=reinterpret_cast<void*>(std::get<safetyhook::InlineHook>(item.hook).trampoline().address());
    std::size_t enabled=0;
    try {
        for(std::size_t i=0;i<prepared.size();++i) {
            if(i==fail_index) throw std::runtime_error("Injected activation failure (test)");
            if(!std::visit([](auto& h){ return static_cast<bool>(h.enable()); },prepared[i].hook)) throw std::runtime_error("Hook activation failed");
            ++enabled;
            auto& range=prepared[i].range;
            if(base_[range.start]!=0xe9 || !FlushInstructionCache(GetCurrentProcess(),nullptr,0)) throw std::runtime_error("Hook activation/cache verification failed");
        }
    } catch(...) {
        while(enabled) {
            auto& item=prepared[--enabled];
            if(!std::visit([](auto& h){ return static_cast<bool>(h.disable()); },item.hook)) std::terminate();
            const auto& original=std::visit([](auto& h)->const std::vector<std::uint8_t>& { return h.original_bytes(); },item.hook);
            if(std::memcmp(base_+item.range.start,original.data(),original.size())) std::terminate();
        }
        if(!FlushInstructionCache(GetCurrentProcess(),nullptr,0)) std::terminate();
        for(auto& item:prepared) if(item.original_out) *item.original_out=nullptr;
        throw;
    }
    for(auto& item:prepared) installed_.push_back(std::move(item));
}
void HookManager::remove(std::string_view module) {
    for(auto it=installed_.rbegin();it!=installed_.rend();++it) if(it->range.module==module) {
        if(!std::visit([](auto& h){ return static_cast<bool>(h.disable()); },it->hook)) throw std::runtime_error("Hook rollback failed");
        const auto& original=std::visit([](auto& h)->const std::vector<std::uint8_t>& { return h.original_bytes(); },it->hook);
        if(std::memcmp(base_+it->range.start,original.data(),original.size())) throw std::runtime_error("Restored code mismatch");
        if(it->original_out) *it->original_out=nullptr;
    }
    if(!FlushInstructionCache(GetCurrentProcess(),nullptr,0)) throw std::runtime_error("Rollback cache flush failed");
    std::erase_if(installed_,[&](const auto& item){ return item.range.module==module; });
}
}
