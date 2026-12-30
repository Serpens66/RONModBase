#pragma once

#include "hooks/manager.hpp"
#include "mods/virtual_rules.hpp"
#include "core/platform.hpp"
#include <RoNFixes/xml_paths.h>
#include <array>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <utility>

namespace rf {
void bind_final_rules(mod_settings::FinalRules callback) noexcept;
std::filesystem::path active_xml_package();

// A provider can return the very same path as a prepared package. Preserve
// its decision across the game's suffix probe, even for nested XML loads.
class XmlProviderFrames {
    std::vector<std::pair<std::uintptr_t, const void*>> claimed_;
public:
    bool consume(std::uintptr_t frame, const void* target) {
        const auto count = claimed_.size();
        std::erase(claimed_, std::make_pair(frame,target));
        return count != claimed_.size();
    }
    void claim(std::uintptr_t frame, const void* target) {
        claimed_.emplace_back(frame,target);
    }
};

class XmlOverlayFiles {
    std::mutex mutex_;
    std::filesystem::path directory_;
    std::vector<std::filesystem::path> files_;
    std::map<std::string, std::filesystem::path> generic_revisions_;
    std::filesystem::path write_locked(std::string_view xml);
public:
    ~XmlOverlayFiles();
    std::filesystem::path write(std::string_view xml);
    std::filesystem::path prepare_generic(const std::filesystem::path& base, const std::filesystem::path& patch,
                                         bool& reused);
};

class XmlPathDispatch {
    struct Subscriber {
        std::string owner;
        RONModBaseResolveXmlPathV1Fn resolve;
    };
    struct Claim {
        std::string owner;
        std::wstring source;
        std::string digest;
        Handle lock;
    };
    struct CategoryLabel {
        std::string owner;
        std::wstring key;
        std::wstring text;
        std::optional<std::int32_t> data;
        std::array<std::uint32_t, 5> native{};
    };
    std::vector<Subscriber> subscribers_;
    static void* original_texture_path_;
    std::map<std::wstring, Claim, std::less<>> claims_;
    std::map<std::pair<std::uint32_t, std::uint32_t>, CategoryLabel> category_labels_;
    std::uintptr_t image_{};
    bool attached_{};
public:
    ~XmlPathDispatch();
    bool subscribe(std::string_view owner, RONModBaseResolveXmlPathV1Fn resolve);
    enum class ExistingRoute { conflict, same_pinned_source, same_content };
    std::uint32_t claim(std::string_view owner, std::span<const RONModBaseXmlPathClaimV1> paths,
                        RONModBaseXmlPathConflictV1* conflict, const std::function<std::uint32_t()>& reserve_hook,
                        bool allow_textures = false, ExistingRoute reuse = ExistingRoute::conflict);
    std::uint32_t claim_map_label(std::string_view owner, std::uint32_t id, const wchar_t* key,
                                  const wchar_t* label, RONModBaseMapStyleLabelConflictV1* conflict,
                                  const std::function<std::uint32_t()>& reserve_hook);
    std::uint32_t claim_category_labels(std::string_view owner, std::span<const RONModBaseCategoryLabelV1> labels,
        RONModBaseCategoryLabelConflictV1* conflict, const std::function<std::uint32_t()>& reserve_hook);
    static HookRequest category_label_plan();
    static HookRequest population_summary_label_plan();
    std::string fingerprint(std::string_view owner) const;
    bool exact_source(std::wstring_view path) const noexcept;
    void attach(std::uintptr_t image = 0);
    std::wstring resolve(std::wstring_view logical, std::wstring_view resolved) const;
    static HookRequest plan();
    static HookRequest exact_plan();
    static HookRequest texture_plan();
    const wchar_t* resolve_texture(std::wstring_view base_dir, std::wstring_view name) const;

    static HookRequest overlay_plan();

private:
    void replace_category_argument(safetyhook::Context& context, std::uint32_t id, std::uint32_t index,
        std::uintptr_t rows) const noexcept;
    static void replace_category_label(safetyhook::Context& context) noexcept;
    static void replace_population_summary_label(safetyhook::Context& context) noexcept;
    static void* __fastcall redirect_texture(void* tileset, void*, void* result, const void* base_dir, const void* name);
};
}
