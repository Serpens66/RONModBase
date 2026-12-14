#pragma once

#include "hooks/manager.hpp"
#include "core/platform.hpp"
#include <RoNFixes/xml_paths.h>
#include <functional>
#include <map>
#include <mutex>

namespace rf {
std::filesystem::path active_xml_package();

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
    std::vector<Subscriber> subscribers_;
    std::map<std::wstring, Claim, std::less<>> claims_;
    bool attached_{};
public:
    ~XmlPathDispatch();
    bool subscribe(std::string_view owner, RONModBaseResolveXmlPathV1Fn resolve);
    std::uint32_t claim(std::string_view owner, std::span<const RONModBaseXmlPathClaimV1> paths,
                        RONModBaseXmlPathConflictV1* conflict, const std::function<std::uint32_t()>& reserve_hook);
    std::string fingerprint(std::string_view owner) const;
    bool exact_source(std::wstring_view path) const noexcept;
    void attach();
    std::wstring resolve(std::wstring_view logical, std::wstring_view resolved) const;
    static HookRequest plan();
    static HookRequest exact_plan();
    static HookRequest overlay_plan();
};
}
