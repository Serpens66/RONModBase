#pragma once
#include "core/features.hpp"
#include <charconv>
#include <map>
#include <vector>
#include <string>
#include <string_view>
#include <stdexcept>

namespace rf::workshop {
struct Rule {
    std::string category, category_de, name, name_de, help, help_de;
    bool required{true};
    std::vector<std::string> needs, includes, claims, conflicts;
};

inline std::vector<std::string> parts(std::string_view input, char separator = ';') {
    std::vector<std::string> out;
    if (input.empty()) return out;
    for (;;) {
        auto n = input.find(separator);
        out.emplace_back(input.substr(0, n));
        if (n == input.npos) break;
        input.remove_prefix(n + 1);
    }
    return out;
}
inline Rule parse_rule(std::string_view value) {
    auto fields = parts(value, '|');
    if (fields.size() < 5 || fields.size() > 11 || fields[0].empty() || fields[2].empty() ||
        (fields[4] != "required" && fields[4] != "local") || value.find_first_of("\t\r\n") != value.npos)
        throw std::runtime_error("Invalid rule metadata");
    fields.resize(11);
    Rule rule{fields[0],fields[1],fields[2],fields[3],fields[9],fields[10],fields[4]=="required",
        parts(fields[5]),parts(fields[6]),parts(fields[7]),parts(fields[8])};
    for (const auto& claim : rule.claims) {
        const auto pair = parts(claim, ':');
        if (pair.size()!=2 || !valid_feature_id(pair.front()) || !valid_feature_id(pair.back()))
            throw std::runtime_error("Invalid shared mode: " + claim);
    }
    for (const auto* refs : {&rule.needs, &rule.includes, &rule.conflicts}) {
        for (const auto& group : *refs) {
            const auto invalid=[&] { throw std::runtime_error("Invalid dependency: " + group); };
            if (group.empty() || group.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_+./@-:") != group.npos ||
                (refs!=&rule.needs && group.find_first_of("+@/")!=group.npos)) invalid();
            for (std::string_view ref:parts(group,'+')) {
                const auto dot=ref.rfind('.');
                if (dot!=ref.npos) {
                    const auto package=ref.substr(0,dot);
                    if (package.empty() || dot>80 || package.front()<'a' || package.front()>'z' ||
                        package.back()=='.' || package.contains("..") || package.find_first_of("@/:")!=ref.npos) invalid();
                    ref.remove_prefix(dot+1);
                }
                const auto at=ref.find('@');
                if (at==ref.npos) {
                    if (!valid_feature_id(ref)) invalid();
                    continue;
                }
                const auto names=parts(ref.substr(0,at),'/');
                const auto bounds=parts(ref.substr(at+1),':');
                if (names.size()!=2 || !valid_feature_id(names[0]) || !valid_feature_id(names[1]) ||
                    bounds.empty() || bounds.size()>2) invalid();
                std::int64_t previous{};
                for (const auto& bound:bounds) {
                    std::int64_t n{};
                    const auto [end,error]=std::from_chars(bound.data(),bound.data()+bound.size(),n);
                    if (error!=std::errc{} || end!=bound.data()+bound.size() ||
                        (&bound!=&bounds.front() && n<previous)) invalid();
                    previous=n;
                }
            }
        }
    }
    return rule;
}
inline std::string qualify(std::string_view owner, std::string_view name) {
    return name.contains('.') ? std::string(name) : std::string(owner) + "." + std::string(name);
}
}
