#pragma once

#include "hooks/manager.hpp"
#include <RoNFixes/xml_paths.h>

namespace rf {
class XmlPathDispatch {
    struct Subscriber {
        std::string owner;
        RONModBaseResolveXmlPathV1Fn resolve;
    };
    std::vector<Subscriber> subscribers_;
    bool attached_{};
public:
    ~XmlPathDispatch();
    bool subscribe(std::string_view owner, RONModBaseResolveXmlPathV1Fn resolve);
    void attach();
    std::wstring resolve(std::wstring_view logical, std::wstring_view resolved) const;
    static HookRequest plan();
};
}
