#pragma once
#include "workshop_plan.hpp"
#include "mods/feature_rules.hpp"
#include <algorithm>
#include <charconv>
#include <cstring>
#include <map>
#include <set>
#include <span>
#include <sstream>

namespace rf::managed {
using Strings = std::vector<std::string>;
using Dictionary = std::map<std::string, std::string, std::less<>>;
struct Entry {
    std::string id, label, value, reason;
    bool enabled{}, required{}, bundled{};
    Strings needs, claims, conflicts, includes;
};
using Entries = std::map<std::string, Entry, std::less<>>;

inline std::string join(const Strings& fields) {
    std::string result;
    for (const auto& field : fields) {
        if (!result.empty()) result += ';';
        result += field;
    }
    return result;
}
inline std::int64_t number(std::string_view text) {
    std::int64_t result{};
    const auto [end,error] = std::from_chars(text.data(), text.data()+text.size(), result);
    if (error != std::errc{} || end != text.data()+text.size()) throw std::runtime_error("Invalid setting limit");
    return result;
}
// Setting predicates use canonical integer ticks (decimal values use thousandths).
inline bool satisfied(const Entries& entries, const Dictionary& values, std::string_view key) {
    const auto pos = key.find('@');
    if (pos == key.npos) {
        const auto candidate = entries.find(key);
        return candidate != entries.end() && candidate->second.enabled;
    }
    const auto found = values.find(key.substr(0,pos));
    if (found == values.end()) return false;
    const auto range = workshop::parts(key.substr(pos+1), ':');
    if (range.size()==1) return number(found->second) == number(range.front());
    return range.size()==2 && number(found->second)>=number(range[0]) && number(found->second)<=number(range[1]);
}
inline std::string missing(const Entries& entries, const Dictionary& values, const Entry& item) {
    for (const auto& group : item.needs)
        if (!std::ranges::any_of(workshop::parts(group,'+'), [&](const auto& choice) {
                return satisfied(entries,values,choice);
            })) return group;
    for (const auto& id : item.includes)
        if (!satisfied(entries,values,id)) return id;
    return {};
}

inline void verify(const Entries& entries, const Dictionary& values) {
    Dictionary providers;
    for (const auto& [key, e] : entries) {
        if (!e.enabled) continue;
        if (const auto dependency = missing(entries, values, e); !dependency.empty())
            throw std::runtime_error(key + " requires " + dependency);
        for (const auto& other : e.conflicts)
            if (satisfied(entries, values, other)) throw std::runtime_error(key + " conflicts with " + other);
        for (const auto& claim : e.claims) {
            const auto pair = workshop::parts(claim, ':');
            if (pair.size()!=2 || providers.emplace(pair[0],pair[1]).first->second != pair[1])
                throw std::runtime_error("Unresolved feature mode: " + claim);
        }
    }
    // A requirement cycle is valid only if an independent alternative can satisfy it.
    auto remaining = entries;
    for (auto& [key,e] : remaining) e.enabled = false;
    bool progress;
    do {
        progress = false;
        for (const auto& [key,e] : entries)
            if (e.enabled && !remaining.at(key).enabled && missing(remaining,values,e).empty()) {
                remaining.at(key).enabled = true;
                progress = true;
            }
    } while (progress);
    for (const auto& [key,e] : entries)
        if (e.enabled && !remaining.at(key).enabled) throw std::runtime_error("Cyclic requirement: " + key);
}

// The immutable launch mapping carries no executable callbacks or process pointers.
struct Plan {
    Entries entries;
    Dictionary values, presets;
    Strings order;
    automatic_scripts::Order scripts;
    std::map<std::string,std::set<std::string>> dependencies;
    void put(WorkshopPlan& out) const {
        std::string text;
        const auto line = [&](const Strings& fields) {
            for (const auto& field : fields) {
                if (field.find_first_of("\t\r\n") != field.npos || field.contains('\0'))
                    throw std::runtime_error("Invalid plan field");
                text += field;
                text += '\t';
            }
            text.back() = '\n';
        };
        for (const auto& [key,e] : entries)
            line({"F",key,e.id,e.label,e.value,e.reason,e.enabled?"1":"0",e.required?"1":"0",e.bundled?"1":"0",
                join(e.needs),join(e.claims),join(e.conflicts),join(e.includes)});
        for (const auto& [key,value] : values) line({"V",key,value});
        for (const auto& [key,value] : presets) line({"P",key,value});
        for (const auto& entry : scripts) {
            std::ostringstream encoded;
            automatic_scripts::write_entry(encoded, entry);
            line({"B",encoded.str()});
        }
        for (const auto& id : order) {
            line({"O",id});
            if (const auto it=dependencies.find(id);it!=dependencies.end())
                for (const auto& dep:it->second) line({"D",id,dep});
        }
        if (text.size()>out.rules.size()) throw std::runtime_error("Launch metadata exceeds capacity");
        std::memcpy(out.rules.data(),text.data(),text.size());
        out.rules_size = static_cast<std::uint32_t>(text.size());
    }
};
}
namespace rf {
inline void apply_managed_plan(Config& config, const WorkshopPlan* source) {
    if (!source || !source->rules_size) return;
    if (source->rules_size > source->rules.size() || source->option_count > source->options.size() ||
        source->plugin_count > source->plugins.size()) throw std::runtime_error("Invalid launcher plan size");
    managed::Plan plan;
    for (const auto& line : workshop::parts({source->rules.data(),source->rules_size},'\n')) {
        if (line.empty()) continue;
        const auto fields = workshop::parts(line,'\t');
        if (fields.size()==13 && fields[0]=="F" && valid_feature_id(fields[2])) {
            for (auto i:{6,7,8}) if (fields[i]!="0" && fields[i]!="1")
                throw std::runtime_error("Invalid feature flag");
            if (!fields[1].ends_with("."+fields[2])) throw std::runtime_error("Invalid qualified ID");
            managed::Entry e{fields[2],fields[3],fields[4],fields[5],fields[6]=="1",fields[7]=="1",fields[8]=="1",
                workshop::parts(fields[9]),workshop::parts(fields[10]),workshop::parts(fields[11]),workshop::parts(fields[12])};
            if (!plan.entries.emplace(fields[1],e).second) throw std::runtime_error("Duplicate planned feature");
        } else if (fields.size()==3 && fields[0]=="V") {
            if (!plan.values.emplace(fields[1],fields[2]).second) throw std::runtime_error("Duplicate planned setting");
        }
        else if (fields.size()==3 && fields[0]=="P") {
            if (!plan.presets.emplace(fields[1],fields[2]).second) throw std::runtime_error("Duplicate planned setting");
        }
        else if (fields.size()==2 && fields[0]=="B") {
            std::istringstream encoded(fields[1]);
            automatic_scripts::read_entry(encoded, plan.scripts);
            if (std::string tail; encoded >> tail) throw std::runtime_error("Invalid launcher BHS record");
        }
        else if (fields.size()==2 && fields[0]=="O" && valid_feature_id(fields[1])) plan.order.push_back(fields[1]);
        else if (fields.size()==3 && fields[0]=="D" && fields[1]!=fields[2] &&
                !plan.order.empty() && fields[1]==plan.order.back() &&
                std::ranges::find(plan.order,fields[2])!=plan.order.end() &&
                plan.dependencies[fields[1]].insert(fields[2]).second) continue;
        else throw std::runtime_error("Invalid launcher record");
    }
    managed::verify(plan.entries,plan.values);
    if (!plan.scripts.empty()) automatic_scripts::complete(plan.scripts);
    std::set<std::string> roster(plan.order.begin(),plan.order.end());
    if (roster.size()!=plan.order.size() || roster.size()!=source->plugin_count)
        throw std::runtime_error("Plugin selection differs from launcher plan");
    for (const auto& plugin:std::span(source->plugins).first(source->plugin_count))
        if (plugin.id[sizeof(plugin.id)-1] || !roster.erase(plugin.id))
            throw std::runtime_error("Unexpected staged plugin");
    std::set<std::string> options;
    for (const auto& option:std::span(source->options).first(source->option_count)) {
        if (option.id[sizeof(option.id)-1] || !options.emplace(option.id).second ||
            option.mode>WorkshopOptionMode::launcher_enabled)
            throw std::runtime_error("Invalid staged option");
        const auto inherited=config.fixes.find(option.id);
        const bool expected=option.mode>=WorkshopOptionMode::launcher_disabled ?
            option.mode==WorkshopOptionMode::launcher_enabled : inherited!=config.fixes.end() ?
            inherited->second : option.mode==WorkshopOptionMode::package_enabled;
        if (!std::ranges::any_of(plan.entries,[&](const auto& pair) {
                return pair.second.id==option.id && pair.second.enabled==expected;
            })) throw std::runtime_error("Staged options differ from launcher plan: "+std::string(option.id));
    }

    for (const auto& [key,e] : plan.entries) {
        if (!config.planned_labels.emplace(e.id,e.label).second) throw std::runtime_error("Duplicate planned ID: "+e.id);
        config.fixes[e.id] = e.enabled;
        if (key=="base."+e.id && is_fix_plugin(e.id) && fix_plugin(e.id)==e.id) config.plugins[e.id]=e.enabled;
        if (e.required) config.planned_required.insert(e.id);
        if (e.bundled && e.enabled) config.planned_bundled.insert(e.id);
        if (!e.reason.empty()) config.planned_reasons[e.id]=e.reason;
        if (!e.value.empty()) config.planned_values[e.id]=e.value;
    }
    config.planned_order=std::move(plan.order);
    config.planned_dependencies=std::move(plan.dependencies);
    config.planned_settings=std::move(plan.presets);
    config.bhs_order=std::move(plan.scripts);
}
}
