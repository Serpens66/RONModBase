#pragma once
#include <safetyhook.hpp>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <variant>
#include <limits>
namespace rf {
enum class HookKind { inline_hook, mid_hook };
struct HookRequest {
    std::string name;
    std::uint32_t rva{};
    std::vector<std::uint8_t> expected;
    HookKind kind{};
    void* destination{};
    // Each inline hook may publish its original trampoline before activation.
    // The receiver must be unique, initially null, and live through rollback.
    void** original_out{};
    std::string feature_id{};
};
struct HookRange {
    std::string module;
    std::uint32_t start{}, length{};
    std::string site, feature_id;
};
bool ranges_overlap(std::uint32_t a, std::size_t an, std::uint32_t b, std::size_t bn);
class HookManager {
    using Hook = std::variant<safetyhook::InlineHook,safetyhook::MidHook>;
    struct Installed { HookRange range; Hook hook; void** original_out{}; };
    std::uint8_t* base_;
    std::size_t size_;
    std::string binary_name_;
    std::vector<Installed> installed_;
public:
    HookManager(void* base, std::size_t size, std::string binary_name = "target image")
        : base_(static_cast<std::uint8_t*>(base)), size_(size), binary_name_(std::move(binary_name)) {}
    ~HookManager();
    HookManager(const HookManager&)=delete;
    HookManager& operator=(const HookManager&)=delete;
    void validate(std::span<const HookRequest> requests) const;
    void install(std::string_view module, std::span<const HookRequest> requests);
    // Only before game callbacks can run. Runtime deliberately never exposes hot removal.
    void remove(std::string_view module);
    std::size_t count() const { return installed_.size(); }
#ifdef RONFIXES_TESTING
    void install_test_failure(std::string_view module,std::span<const HookRequest> requests,std::size_t fail_index);
#endif
private:
    void validate(std::span<const HookRequest> requests, std::string_view transaction) const;
    void install_impl(std::string_view module,std::span<const HookRequest> requests,std::size_t fail_index);
};
}
