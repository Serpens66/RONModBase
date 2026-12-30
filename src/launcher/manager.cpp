#include "manager_ui.hpp"
#ifdef RONMODBASE_LOAD_PROBE
#include "outcome_launcher.hpp"
#endif
#include "core/launcher_language.hpp"
#include "mods/base_rules.hpp"
#include "mods/mod_settings.hpp"
#include "mods/mod_settings_paths.hpp"
#include "mods/virtual_rules.hpp"

#include "core/features.hpp"
#include "fixes/additive_mods/rules.hpp"
#include <algorithm>
#include <fstream>
#include <iomanip>
#include <cwctype>
#include <set>
#include <sstream>
#include <tuple>

namespace rf::manager {
namespace fs = std::filesystem;
namespace {
bool digest(std::string_view text) {
    return text.size() == 64 && std::ranges::all_of(text, [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

bool valid_source(std::string_view source) {
    return source == "local" || (source.starts_with("workshop:") && source.size() > 9 &&
        source.size() <= 29 && std::ranges::all_of(source.substr(9), [](char c) { return c >= '0' && c <= '9'; }));
}

// This is a path namespace only. Package approvals still compare full SHA-256 digests.
std::string path_key(std::wstring key) {
    CharLowerBuffW(key.data(), static_cast<DWORD>(key.size()));
    const auto bytes = utf8(key);
    return sha256({reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()}).substr(0, 20);
}

fs::path approval_state(const Model& model, const Row& row) {
    return row.package.local ? model.state : workshop_state();
}

void add_problem(Row& row, std::wstring_view message) {
    if (!row.problem.empty()) row.problem += L"\r\n";
    row.problem += message;
}
fs::path feature_preferences(const Model& model) {
    const auto standard = fs::absolute(model.installation / L"RONModBase.ini").lexically_normal();
    const auto profile = model.profile.empty() ? standard : fs::absolute(model.profile).lexically_normal();
    if (CompareStringOrdinal(standard.c_str(), -1, profile.c_str(), -1, TRUE) == CSTR_EQUAL)
        return model.state / L"Features.ini";
    return model.state / ("Features-" + path_key(profile.wstring()) + ".ini");
}

void atomic_preferences(const fs::path& path, const std::string& bytes) {
    fs::create_directories(path.parent_path());
    const auto temp = path.parent_path() / (L"Launcher-" + std::to_wstring(GetCurrentProcessId()) + L".tmp");
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out << bytes;
        out.close();
        if (!out) {
            DeleteFileW(temp.c_str());
            throw std::runtime_error("Cannot write launcher preferences");
        }
    }
    if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        throw std::runtime_error("Cannot replace launcher preferences");
    }
}

}

fs::path install_state(const fs::path& installation) {
    return workshop_state().parent_path() / L"Launcher" / path_key(fs::canonical(installation).wstring());
}

std::wstring wide(std::string_view text) {
    if (text.empty()) return {};
    const auto length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(length, L'\0');
    if (length)
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length);
    return result;
}

const wchar_t* Model::t(const wchar_t* english, const wchar_t* deutsch) const {
    return german ? deutsch : english;
}

std::wstring capability_name(const Model& model, std::string_view capability) {
    if (capability == "integer_random_mapping") return model.t(L"Random number rules", L"Zufallsregeln");
    if (capability=="path_search_work") return model.t(L"Pathfinding",L"Wegsuche");
    if (capability=="camera_zoom") return model.t(L"Camera zoom",L"Kamera-Zoom");
    if (capability=="great_lakes_data") return model.t(L"Great Lakes map files",L"Great-Lakes-Kartendaten");
    if (capability.starts_with("choice_")) return model.t(L"Exclusive options",L"Unvereinbare Optionen");
    return wide(capability);
}

std::wstring mode_name(const Model& model, std::string_view mode) {
    if (mode=="original") return model.t(L"Original behaviour",L"Originalverhalten");
    if (mode == "cbp_alpha11") return L"CBP Alpha 11";
    if (mode == "mixed_multiply_high") return L"New Worlds Mixed";
    if (mode=="fixed_250") return model.t(L"Longer searches for all routes",L"Längere Suche für alle Wege");
    if (mode=="quota_250_4") return model.t(L"Limit lengthy route searches",L"Lange Wegsuchen begrenzen");
    if (mode=="level_2") return model.t(L"Two extra zoom steps", L"Zwei weitere Zoomstufen");
    if (mode=="level_3") return model.t(L"One extra zoom step", L"Eine weitere Zoomstufe");
    if (mode=="stock") return model.t(L"Original map files", L"Originale Kartendateien");
    if (mode=="z38") return model.t(L"New Worlds map files (z38)", L"New-Worlds-Kartendateien (z38)");
    for (const auto& row:model.rows) {
        const auto feature=row.features.find(mode);
        if (feature!=row.features.end() && !feature->second.name.empty()) return feature->second.name;
    }
    return wide(mode);
}

std::wstring feature_name(const Model& model, std::string_view feature) {
    if (feature == "roncbpexe_random_mapping") return L"CBP Alpha 11";
    if (feature == "new_worlds_integer_random_mapping") return L"New Worlds Mixed";
    if (feature == "new_worlds_whole_world") return model.t(L"New Worlds world generator", L"New-Worlds-Weltgenerator");
    if (feature.starts_with("roncbpexe_")) feature.remove_prefix(std::string_view("roncbpexe_").size());
    if (feature.starts_with("new_worlds_")) feature.remove_prefix(std::string_view("new_worlds_").size());
    auto name = wide(feature);
    std::replace(name.begin(), name.end(), L'_', L' ');
    if (!name.empty()) name.front() = static_cast<wchar_t>(towupper(name.front()));
    return name;
}

bool Row::can_enable() const {
    return !missing && package.compatible() &&
        std::ranges::any_of(package.plugins, [&](const auto& entry) { return entry.second || package.rules.contains(entry.first); });
}

#include "manager_profiles.hpp"
#include "manager_groups.hpp"
#include "manager_share.hpp"
#include "manager_alternatives.hpp"

void Model::read() {
    const auto path = state / L"Launcher.ini";
    std::error_code error;
    if (!fs::exists(path, error)) return;
    if (fs::file_size(path, error) > 65536 || error) return;
    std::ifstream input(path);
    std::string line, section;
    decltype(choices) parsed;
    bool quick_value = false;
    bool have_quick = false;
    auto preferred = Language::automatic;
    std::wstring name=L"Standard";
    while (std::getline(input, line)) {
        if (line.starts_with("\xef\xbb\xbf")) line.erase(0, 3);
        const auto start = line.find_first_not_of(" \t\r");
        if (start == line.npos) continue;
        line = line.substr(start, line.find_last_not_of(" \t\r") - start + 1);
        if (line.front() == ';' || line.front() == '#') continue;
        if (line.front() == '[' && line.back() == ']') {
            section = line;
            continue;
        }
        const auto equals = line.find('=');
        if (equals == line.npos) return;
        const auto trim = [](std::string_view text) {
            const auto first = text.find_first_not_of(" \t");
            if (first == text.npos) return std::string_view{};
            return text.substr(first, text.find_last_not_of(" \t") - first + 1);
        };
        const auto key = trim(std::string_view(line).substr(0, equals));
        const auto value = trim(std::string_view(line).substr(equals + 1));
        if (section == "[launcher]" && key == "quick_start") {
            if (have_quick || (value != "true" && value != "false")) return;
            have_quick = true;
            quick_value = value == "true";
        } else if (section == "[launcher]" && key == "language") {
            preferred = value == "en" ? Language::english : value == "de" ? Language::deutsch : Language::automatic;
        } else if (section == "[launcher]" && key == "profile") {
            if (valid_profile_name(wide(value))) name=wide(value);
        } else if (section == "[enabled]") {
            const auto comma = value.find(',');
            if (comma == value.npos || key.size() > 80 || !additive_mods::valid_mod_id(key) ||
                !valid_source(value.substr(0, comma)) || !digest(value.substr(comma + 1)) ||
                !parsed.try_emplace(std::string(key), Selection{
                    std::string(value.substr(0, comma)), std::string(value.substr(comma + 1))}).second)
                return;
        }
    }
    if (!input.eof() || !have_quick) return;
    choices = std::move(parsed);
    active_profile = name;
    quick = quick_value;
    set_language(preferred);
}

void Model::save() const {
    std::ostringstream content;
    content << "[launcher]\r\nquick_start=" << (quick ? "true" : "false") << "\r\nlanguage="
            << (language == Language::english ? "en" : language == Language::deutsch ? "de" : "auto")
            << "\r\nprofile=" << utf8(saved ? saved->name : active_profile)
            << "\r\n\r\n[enabled]\r\n";
    for (const auto& [id, choice] : (saved ? saved->selection : choices))
        content << id << '=' << choice.source << ',' << choice.digest << "\r\n";
    atomic_preferences(state / L"Launcher.ini", content.str());
}

void Model::read_feature_preferences() {
    const auto path = feature_preferences(*this);
    std::error_code error;
    if (fs::file_size(path, error) > 1024 * 1024 || error) return;
    std::ifstream input(path);
    std::string line;
    if (!std::getline(input, line) || (line != "format=1" && line != "format=1\r")) return;
    decltype(feature_overrides) overrides;
    decltype(mode_choices) choices_by_mode;
    automatic_scripts::Order scripts;
    std::optional<bool> laa;
    while (std::getline(input, line)) {
        if (line.ends_with('\r')) line.pop_back();
        std::istringstream fields(line);
        std::string type, first, second, feature, value, extra;
        if (!(fields >> type)) return;
        if (type == "bhs") {
            try { automatic_scripts::read_entry(fields, scripts); }
            catch (const std::exception&) { return; }
            if (fields >> extra) return;
            continue;
        }
        if (!(fields >> first >> second)) return;
        if (type == "engine") {
            if ((fields >> extra) || first != "large_address_aware" || laa ||
                (second != "true" && second != "false")) return;
            laa = second == "true";
        } else if (type == "mode") {
            if ((fields >> extra) || !valid_feature_id(first) || !valid_feature_id(second) ||
                !choices_by_mode.emplace(first, second).second) return;
        } else if (type == "feature") {
            if (!(fields >> feature >> value) || (fields >> extra) || first.size() > 80 ||
                !additive_mods::valid_mod_id(first) || !valid_source(second) || !valid_feature_id(feature) ||
                (value != "true" && value != "false") ||
                !overrides[{first, second}].emplace(feature, value == "true").second) return;
        } else return;
    }
    if (!input.eof()) return;
    try { automatic_scripts::complete(scripts); }
    catch (const std::exception&) { return; }
    if (laa) { large_address_aware = *laa; large_address_aware_override = *laa; }
    feature_overrides.swap(overrides);
    mode_choices.swap(choices_by_mode);
    bhs_order.swap(scripts);
}

void Model::save_feature_preferences() const {
    std::ostringstream content;
    content << "format=1\r\n";
    if (large_address_aware_override)
        content << "engine large_address_aware " << (*large_address_aware_override ? "true" : "false") << "\r\n";
    for (const auto& [key, options] : feature_overrides)
        for (const auto& [id, value] : options)
            content << "feature " << key.first << ' ' << key.second << ' ' << id << ' ' <<
                (value ? "true" : "false") << "\r\n";
    for (const auto& [capability, mode] : mode_choices)
        content << "mode " << capability << ' ' << mode << "\r\n";
    if (bhs_order.size()>1) for (const auto& entry:bhs_order) {
        content << "bhs ";
        automatic_scripts::write_entry(content,entry);
        content << "\r\n";
    }
    atomic_preferences(feature_preferences(*this), content.str());
}

void Model::edit_features(const Row& row, const FeatureOverrides& changes, bool reset) {
    if (!reset && changes.empty()) return;
    auto old_overrides = feature_overrides;
    const auto key = std::pair(row.package.id, row.source);
    if (reset) feature_overrides.erase(key);
    for (const auto& [id, value] : changes)
        if (row.package.fixes.contains(id)) feature_overrides[key].insert_or_assign(id, value);
    try { if (!saved) save_feature_preferences(); }
    catch (...) {
        feature_overrides.swap(old_overrides);
        throw;
    }
    validate();
}

void Model::choose_mode(std::string_view capability, std::string_view mode) {
    const auto active = modes.find(capability);
    if (active == modes.end() || !active->second.providers.contains(mode)) return;
    automatic_changes=0;
    if (saved) previous=snapshot();
    auto old_modes = mode_choices;
    mode_choices.insert_or_assign(mode_keys.at(std::string(capability)), std::string(mode));
    try { if (!saved) save_feature_preferences(); }
    catch (...) {
        mode_choices.swap(old_modes);
        throw;
    }
    validate();
}

FeatureOverrides Model::launch_overrides(const Row& row) const {
    FeatureOverrides result;
    const auto user = feature_overrides.find({row.package.id, row.source});
    for (const auto& [id, feature] : row.features)
        if (feature.effective != feature.inherited ||
            (user != feature_overrides.end() && user->second.contains(id)))
            result.emplace(id, feature.effective);
    return result;
}

void Model::scan() {
    std::vector<Row> found;
    auto add = [&](workshop::Package package) {
        const auto source = package.local ? "local" : "workshop:" + package.item_id;
        const auto name = wide(package.name.empty() ? package.id : package.name);
        auto& row = found.emplace_back(Row{std::move(package), source, name});
        try {
            row.approved = workshop::is_approved(row.package, approval_state(*this, row));
        } catch (const std::exception& error) {
            row.note = wide(error.what());
            log.write("MOD_MANAGER approval unavailable: " + std::string(error.what()));
        }
    };
    const auto directory = installation / L"patch-mods";
    try {
        if (fs::exists(directory)) {
            for (const auto& entry : fs::directory_iterator(directory)) {
                if (!entry.is_directory()) continue;
                try {
                    auto package = workshop::inspect_local(entry.path());
                    if (!package) throw std::runtime_error("ronmodbase-mod.ini is missing");
                    if (entry.path().filename().wstring() != wide(package->id))
                        throw std::runtime_error("Package folder must be named " + package->id);
                    add(std::move(*package));
                } catch (const std::exception& error) {
                    const auto name = entry.path().filename().wstring();
                    log.write("MOD_MANAGER rejected " + utf8(name) + ": " + error.what());
                    found.push_back(Row{{}, "local", name, wide(error.what())});
                }
            }
        }
    } catch (const std::exception& error) {
        found.push_back(Row{{}, "local", L"patch-mods", wide(error.what())});
    }
    if (!no_workshop) {
        try {
            std::vector<std::pair<std::string, std::string>> rejected;
            for (auto& package : discover_native_workshop(game, log, &rejected)) add(std::move(package));
            for (const auto& [item, error] : rejected)
                found.push_back(Row{{}, "workshop:" + item, L"Steam Workshop " + wide(item), wide(error)});
        } catch (const std::exception& error) {
            log.write("MOD_MANAGER Workshop unavailable: " + std::string(error.what()));
            found.push_back(Row{{}, "workshop:", L"Steam Workshop", wide(error.what())});
        }
    }
    for (const auto& [id, selection] : choices) {
        if (no_workshop && selection.source.starts_with("workshop:")) continue;
        if (std::ranges::none_of(found, [&](const Row& row) {
                return row.package.id == id && row.source == selection.source;
            })) {
            workshop::Package package;
            package.id = id;
            found.push_back(Row{std::move(package), selection.source, wide(id), {}, {}, true, true});
        }
    }
    std::ranges::sort(found, [](const Row& left, const Row& right) {
        return std::tie(left.name, left.source) < std::tie(right.name, right.source);
    });
    rows = std::move(found);
    validate();
}

void Model::validate() {
    std::map<std::string_view, Row*> selected;
    std::map<std::string_view, Row*> plugins, options;
    modes.clear();
    for (auto& row : rows) {
        row.problem = row.note;
        row.features.clear();
        // Single-feature DLLs are selectable even if their manifest default is off.
        for (const auto& [id, enabled] : row.package.plugins)
            if (row.package.rules.contains(id)) row.package.fixes.try_emplace(id,enabled);
        const auto user = feature_overrides.find({row.package.id, row.source});
        for (const auto& [id, value] : row.package.fixes) {
            const auto profile_entry = config.fixes.find(id);
            const auto inherited = profile_entry != config.fixes.end() ? profile_entry->second : value;
            auto requested = inherited;
            if (user != feature_overrides.end()) {
                const auto preference = user->second.find(id);
                if (preference != user->second.end()) requested = preference->second;
            }
            row.features.emplace(id, FeaturePreview{inherited, requested, requested, {}});
        }
        const auto choice = choices.find(row.package.id);
        row.selected = choice != choices.end() && choice->second.source == row.source;
        if (row.package.id.empty()) continue;
        if (row.missing) {
            add_problem(row, t(L"Selected package is missing or invalid. Reinstall it or deactivate it.",
                               L"Das Paket fehlt oder ist ungültig. Installiere es erneut oder deaktiviere es."));
            continue;
        }
        if (!row.package.compatible())
            add_problem(row, t(L"Requires a different game build or RONModBase SDK.", L"Benötigt einen anderen Spielbuild oder ein anderes RONModBase-SDK."));
        else if (!row.can_enable())
            add_problem(row, t(L"This package enables no plugins.", L"Dieses Paket aktiviert keine Plugins."));
        if (!row.selected) continue;
        if ((!row.approved && !consent.contains(trust_key(row))) || choice->second.digest != row.package.digest)
            add_problem(row, t(L"Confirm this version before playing.", L"Bestätige vor dem Spielen diese Version."));
        selected.emplace(row.package.id, &row);
        for (const auto& [option, value] : row.package.fixes) {
            const auto [other, unique] = options.emplace(option, &row);
            if (!unique) {
                add_problem(row, t(L"Both packages set ", L"Beide Pakete setzen ") + wide(option) + L" (" + other->second->name + L")");
                add_problem(*other->second, t(L"Both packages set ", L"Beide Pakete setzen ") + wide(option) + L" (" + row.name + L")");
            }
        }
    }
    for (const auto& [id, row] : selected) {
        for (const auto& required : row->package.requires_ids) {
            if (required != "base" && !selected.contains(required))
                add_problem(*row, t(L"Requires active package ", L"Benötigt das aktive Paket ") + wide(required));
        }
        for (const auto& conflict : row->package.conflicts) {
            if (const auto other = selected.find(conflict); other != selected.end()) {
                add_problem(*row, t(L"Incompatible with ", L"Inkompatibel mit ") + other->second->name);
                add_problem(*other->second, t(L"Incompatible with ", L"Inkompatibel mit ") + row->name);
            }
        }
    }
    resolve_rules();
    for (auto& row : rows) if (row.selected) {
        for (const auto& [plugin, enabled] : row.package.plugins) {
            if (!(row.features.contains(plugin) ? row.features.at(plugin).effective : enabled)) continue;
            const auto legacy = config.plugins.find(plugin);
            if (legacy != config.plugins.end() && legacy->second)
                add_problem(row, t(L"The profile also enables plugin ", L"Das Profil aktiviert ebenfalls Plugin ") + wide(plugin));
            const auto [other, unique] = plugins.emplace(plugin, &row);
            if (!unique) {
                add_problem(row, t(L"Duplicate plugin ", L"Doppeltes Plugin ") + wide(plugin) + L" (" + other->second->name + L")");
                add_problem(*other->second, t(L"Duplicate plugin ", L"Doppeltes Plugin ") + wide(plugin) + L" (" + row.name + L")");
            }
        }
    }
}

// Called after package ownership, selection and approval checks.
void Model::resolve_rules() {
    plan = {};
    alternatives.clear();
    VariantCatalog catalog{*this};
    mode_keys.clear();
    base = {};
    base.name = L"RONModBase";
    base.source = "local";
    base.package.id = "base";
    base.package.version = RONMODBASE_RELEASE_VERSION;
    base.selected = base.approved = true;
    for (const auto& line : workshop::parts(workshop::base_rules,'\n')) {
        const auto sep = line.find('=');
        if (sep!=line.npos) base.package.rules.emplace(line.substr(0,sep),workshop::parse_rule(line.substr(sep+1)));
    }
    for (auto id : rf::features) {
        const auto inherited = config.enabled(id);
        const auto key = std::string(id);
        base.package.fixes.emplace(key,inherited);
        const auto pref = feature_overrides.find({"base","local"});
        const bool requested = pref!=feature_overrides.end() && pref->second.contains(key) ?
            pref->second.at(key) : inherited;
        base.features.emplace(key,FeaturePreview{inherited,requested,requested,{}});
    }
    std::vector<Row*> all{&base};
    for (auto& row : rows) all.push_back(&row);
    std::map<std::string,Row*,std::less<>> packages, owners;
    std::map<std::string,std::set<std::string>> dependencies;
    std::map<std::string,std::vector<std::pair<std::string,std::string>>> providers;
    const auto full = [](const Row& row,const std::string& id) { return row.package.id+"."+id; };
    for (auto* row : all) {
        row->values.clear();
        row->invalid_values.clear();
        const auto& pkg = row->package;
        if (row->selected) packages[pkg.id]=row;
        for (auto& [id,f] : row->features) {
            f.name=feature_name(*this,id);
            f.category=t(L"General",L"Allgemein");
            f.networked=true;
            const auto key=full(*row,id);
            managed::Entry entry;
            entry.id=id;
            if (const auto rule=pkg.rules.find(id); rule!=pkg.rules.end()) {
                const auto& r=rule->second;
                f.name=wide(german && !r.name_de.empty()?r.name_de:r.name);
                f.category=wide(german && !r.category_de.empty()?r.category_de:r.category);
                f.description=wide(german && !r.help_de.empty()?r.help_de:r.help);
                f.networked=r.required;
                for (const auto& group:r.needs) {
                    std::string normalized;
                    for (const auto& alt:workshop::parts(group,'+')) {
                        if (!normalized.empty()) normalized+='+';
                        normalized+=workshop::qualify(pkg.id,alt);
                    }
                    entry.needs.push_back(normalized);
                }
                for (const auto& ref:r.includes) entry.includes.push_back(workshop::qualify(pkg.id,ref));
                for (const auto& ref:r.conflicts) entry.conflicts.push_back(workshop::qualify(pkg.id,ref));
                entry.claims=r.claims;
            }
            if (const auto c=pkg.claims.find(id);c!=pkg.claims.end())
                entry.claims.push_back(c->second.capability+":"+c->second.mode);
            entry.required=f.networked || id=="multiplayer_fingerprint";
            entry.enabled=row->selected && f.requested;
            entry.label=utf8(row->name+L" / "+f.name);
            f.includes=entry.includes;
            catalog.add(*row,key,entry);
            if (!row->selected) { f.effective=false; continue; }
            owners[key]=row;
            plan.entries.emplace(key,std::move(entry));
        }
    }
    const auto preview=[&](const std::string& key)->FeaturePreview& {
        return owners.at(key)->features.at(plan.entries.at(key).id);
    };
    const auto describe=[&](const std::string& group) {
        std::wstring result;
        for (const auto& key:workshop::parts(group,'+')) {
            if (!result.empty()) result+=t(L" or ",L" oder ");
            result+=plan.entries.contains(key)?wide(plan.entries.at(key).label):wide(key);
        }
        return result;
    };
    const auto block=[&](const std::string& key,const std::wstring& reason,bool fatal,bool report=true) {
        auto& f=preview(key);
        f.effective=false;
        if (!f.blocking) f.reason=reason;
        f.blocking |= fatal;
        plan.entries.at(key).enabled=false;
        if (fatal && report) add_problem(*owners.at(key), f.name+L" — "+reason);
    };
    for (auto& [id,row]:packages) {
        for (const auto& dep:row->package.requires_ids) dependencies[id].insert(dep);
        for (const auto& [dep,minimum]:row->package.minimum_versions) {
            dependencies[id].insert(dep);
            if (!packages.contains(dep) || additive_mods::parse_mod_version(packages.at(dep)->package.version) <
                    additive_mods::parse_mod_version(minimum))
                add_problem(*row,t(L"Requires ",L"Benötigt ")+wide(dep+" >= "+minimum));
        }
    }
    index_groups(*this,all);
    // Expand profiles before comparing providers, including nested groups.
    bool changed=true;
    while (changed) {
        changed=false;
        for (const auto& [key,e]:plan.entries) if (e.enabled)
            for (const auto& member:e.includes) {
                if (!plan.entries.contains(member)) continue;
                auto& child=plan.entries.at(member);
                auto& f=preview(member);
                if (!child.enabled) {
                    f.effective=child.enabled=f.bundled=child.bundled=true;
                    changed=true;
                }
            }
    }
    for (auto& [key,e]:plan.entries) {
        auto& f=preview(key);
        for (const auto& member:e.includes) {
            f.details+=t(L"Includes: ",L"Enthält: ")+describe(member)+L"\r\n";
            if (e.enabled && plan.entries.contains(member))
                preview(member).details+=t(L"Enabled by: ",L"Aktiviert durch: ")+describe(key)+L"\r\n";
        }
        for (const auto& need:e.needs) f.details+=t(L"Requires: ",L"Benötigt: ")+describe(need)+L"\r\n";
        for (const auto& other:e.conflicts) f.details+=t(L"Excludes: ",L"Schließt aus: ")+describe(other)+L"\r\n";
        for (const auto& claim:e.claims) {
            const auto pair=workshop::parts(claim,':');
            f.details+=capability_name(*this,pair[0])+L" — "+mode_name(*this,pair[1])+L"\r\n";
            if (e.enabled) providers[pair[0]].emplace_back(key,pair[1]);
        }
    }
    // Pair exclusions also use the explicit mode chooser, independent of registration order.
    for (const auto& [key,e]:plan.entries) if (e.enabled)
        for (const auto& other:e.conflicts) if (plan.entries.contains(other) && plan.entries.at(other).enabled) {
            const auto pair=std::minmax(key,other);
            auto& options=providers["choice_"+plan.entries.at(pair.first).id+"_"+plan.entries.at(pair.second).id];
            options={{pair.first,plan.entries.at(pair.first).id},{pair.second,plan.entries.at(pair.second).id}};
        }
    for (const auto& [cap,list]:providers) {
        auto& mode=modes[cap];
        std::string identity=cap;
        for (const auto& [key,value]:list) {
            auto& names=mode.providers[value];
            const auto label=wide(plan.entries.at(key).label);
            if (std::ranges::find(names,label)==names.end()) names.push_back(label);
            const auto& provider=*owners.at(key);
            identity+="\n"+key+"="+value+"@"+provider.source+"/"+provider.package.version;
        }
        auto& token=mode_keys[cap];
        token="m_"+sha256({reinterpret_cast<const std::uint8_t*>(identity.data()),identity.size()}).substr(0,48);
        if (mode.providers.size()==1) mode.selected=mode.providers.begin()->first;
        else if (mode_choices.contains(token) && mode.providers.contains(mode_choices.at(token))) mode.selected=mode_choices.at(token);
        std::set<Row*> notified;
        for (const auto& [key,value]:list) {
            if (mode.selected==value) {
                if (!cap.starts_with("choice_")) plan.entries.at(key).value+=cap+"="+value+" ";
                continue;
            }
            if (mode.selected.empty()) {
                const auto instruction=capability_name(*this,cap)+t(L" — Choose one option.",L" — Wähle eine Möglichkeit.");
                block(key,instruction,true,false);
                if (auto* row=owners.at(key);notified.insert(row).second) add_problem(*row,instruction);
            } else block(key,t(L"Suspended. Selected mode: ",L"Ausgesetzt. Gewählter Modus: ")+mode_name(*this,mode.selected),false);
        }
    }
    catalog.finish();
    struct Value { Row* row; std::string id, feature, raw; std::wstring name, text, help; std::optional<additive_mods::NetworkMode> network_mode; };
    std::vector<Value> settings;
    std::set<Row*> over_limit;
    for (auto* row:all) for (const auto& [plugin,path]:row->package.native_settings) {
        try {
            const auto manifest=mod_settings::load_manifest(path);
            const auto key=std::pair(plugin,manifest.id);
            const auto resolved=this->values.contains(key) ? mod_settings::resolve(manifest,this->values.at(key)) :
                mod_settings::load_preset(manifest,mod_settings::preset_directory(profile,plugin));
            for (const auto& option:manifest.options) {
                const auto translated=mod_settings::display_text(option,german?"de":"en");
                const auto& value=resolved.at(option.id);
                settings.push_back({row,plugin+"/"+option.id,option.required_feature,value,translated.name,
                    wide(value)+L" "+translated.unit,translated.help,option.network_mode});
                if (row->selected) {
                    plan.presets[plugin+"/"+option.id]=value;
                    plan.values[full(*row,plugin+"/"+option.id)]=std::to_string(mod_settings::numeric_value(option,value));
                }
            }
            if (plugin=="ron_new_worlds" && resolved.contains("units_per_player") && resolved.contains("buildings_per_player") &&
                managed::number(resolved.at("units_per_player"))+managed::number(resolved.at("buildings_per_player"))>32000) {
                over_limit.insert(row);
                add_problem(*row,t(L"Units and buildings combined exceed 32,000. Reduce these limits in Mod settings.",L"Einheiten und Gebäude zusammen überschreiten 32.000. Verringere die Werte in den Mod-Einstellungen."));
            }
        } catch (const std::exception& ex) { add_problem(*row,wide(ex.what())); }
    }
    // Propagate suspensions without altering the player's preferences.
    changed=true;
    while (changed) {
        changed=false;
        for (auto& [key,e]:plan.entries) if (e.enabled) {
            if (e.bundled && !std::ranges::any_of(plan.entries,[&](const auto& pair) {
                return pair.second.enabled && std::ranges::find(pair.second.includes,key)!=pair.second.includes.end();
            })) {
                block(key,t(L"Profile inactive",L"Profil inaktiv"),false);
                changed=true;
                continue;
            }
            const auto& pkg=owners.at(key)->package;
            if (const auto p=pkg.prerequisites.find(e.id);p!=pkg.prerequisites.end()) {
                auto mode=modes.find(p->second.capability);
                if (mode==modes.end() || mode->second.selected!=p->second.mode) {
                    block(key,t(L"Suspended. Requires ",L"Ausgesetzt. Benötigt ")+mode_name(*this,p->second.mode),false);
                    changed=true;
                    continue;
                }
            }
            const auto missing=managed::missing(plan.entries,plan.values,e);
            if (!missing.empty()) {
                const bool suspended=std::ranges::any_of(workshop::parts(missing,'+'),[&](const auto& alt) {
                    return plan.entries.contains(alt) && !preview(alt).reason.empty();
                });
                block(key,t(L"Requires ",L"Benötigt ")+describe(missing),!suspended);
                changed=true;
            }
        }
    }
    for (const auto& v:settings) {
        const auto key=full(*v.row,v.feature);
        const bool active=v.row->selected && (v.feature.empty() || (plan.entries.contains(key) && plan.entries.at(key).enabled));
        if (over_limit.contains(v.row) && (v.id=="ron_new_worlds/units_per_player" || v.id=="ron_new_worlds/buildings_per_player"))
            v.row->invalid_values.insert(v.row->values.size());
        v.row->values.emplace_back(v.name,v.text+(active?t(L" (planned)",L" (geplant)"):
            t(L" (inactive) ",L" (inaktiv) "))+(!active && !v.feature.empty()?describe(key):L""),v.help,v.network_mode);
        if (active && !v.feature.empty()) plan.entries.at(key).value+=utf8(v.name+L"="+v.text)+ " ";
    }
    std::map<std::string,std::vector<std::string>> requirements;
    for (auto& [key,e]:plan.entries) {
        auto& f=preview(key);
        e.reason=utf8(f.reason);
        if (!e.enabled) continue;
        const auto& owner=owners.at(key)->package.id;
        for (const auto& target:e.includes)
            if (owners.contains(target) && owners.at(target)->package.id!=owner)
                dependencies[owner].insert(owners.at(target)->package.id);
        for (const auto& group:e.needs) requirements[owner].push_back(group);
    }
    try { managed::verify(plan.entries,plan.values); }
    catch (const std::exception& error) { add_problem(base,wide(error.what())); }
    std::map<std::string,std::vector<std::string>> modules;
    std::set<std::string> ordered;
    while (ordered.size()<packages.size()) {
        const auto before=ordered.size();
        for (auto& [id,row]:packages) {
            if (ordered.contains(id) || !std::ranges::all_of(dependencies[id],[&](const auto& dep) {
                return !packages.contains(dep) || ordered.contains(dep);
            })) continue;
            // Bind an alternative only once a usable provider can actually precede the client.
            auto resolved=dependencies[id];
            if (!std::ranges::all_of(requirements[id],[&](const auto& group) {
                for (const auto& target:workshop::parts(group,'+')) {
                    if (!managed::satisfied(plan.entries,plan.values,target)) continue;
                    const auto dep=target.substr(0,target.rfind('.'));
                    if (dep==id) return true;
                    if (ordered.contains(dep)) {
                        resolved.insert(dep);
                        return true;
                    }
                }
                return false;
            })) continue;
            ordered.insert(id);
            for (const auto& [plugin,enabled]:row->package.plugins)
                if (row->features.contains(plugin)?row->features.at(plugin).effective:enabled) {
                    plan.order.push_back(plugin);
                    modules[id].push_back(plugin);
                    for (const auto& dep:resolved)
                        for (const auto& provider:modules[dep]) plan.dependencies[plugin].insert(provider);
                }
        }
        if (ordered.size()==before) {
            add_problem(base,t(L"Cyclic mod dependency",L"Zyklische Mod-Abhängigkeit"));
            break;
        }
    }
}

std::wstring Model::last_report() const {
    std::ifstream input(profile.parent_path()/L"logs"/L"last-start.txt",std::ios::binary);
    if (!input) return t(L"No launch report available.",L"Noch kein Startbericht verfügbar.");
    return wide(std::string(std::istreambuf_iterator<char>(input),{}));
}

bool Model::bulk_protected(const Row& row,const std::string& id) const {
    return std::ranges::any_of(row.features.at(id).alternatives,[&](const auto& pair) {
        const auto& group=alternatives.at(pair.first);
        if (group.pending || (group.shared && row.selected)) return false;
        if (group.selected.empty()) return mode_choices.contains(group.token);
        return group.selected!=pair.second;
    });
}

bool Model::confirm_edit(HWND owner,const Row& row,const FeatureOverrides& changes,bool reset,bool bulk) {
    if (!saved) begin_preview();
    auto draft=*this;
    const auto key=std::pair(row.package.id,row.source);
    if (reset) {
        draft.feature_overrides.erase(key);
        for (const auto& [id,f]:row.features) for (const auto& [cap,value]:f.alternatives)
            draft.mode_choices.erase(alternatives.at(cap).token);
    }
    std::set<std::string> off;
    for (const auto& [id,on]:changes) if (row.features.contains(id)) {
        if (bulk && on && bulk_protected(row,id)) continue;
        draft.feature_overrides[key][id]=on;
        if (!on) {
            off.emplace(row.package.id+"."+id);
            if (!reset && !row.features.at(id).includes.empty())
                for (const auto& ref:descendants(*this,row,id)) {
                    const auto* target=group_owner(*this,row,ref);
                    const auto child=ref.substr(ref.rfind('.')+1);
                    if (!target || !target->features.contains(child)) continue;
                    if (target==&row && changes.contains(child) && changes.at(child)) continue;
                    draft.feature_overrides[{target->package.id,target->source}][child]=false;
                    off.insert(ref);
                }
        }
    }
    if (!row.selected) {
        split_groups(*this,draft,row,off);
        automatic_changes=0;
        // A second source can share a package ID with the active one. Its preferences are private.
        draft.validate();
        if (draft.feature_overrides==feature_overrides && draft.mode_choices==mode_choices) return false;
        previous=snapshot();
        feature_overrides.swap(draft.feature_overrides);
        mode_choices.swap(draft.mode_choices);
        validate();
        return true;
    }
    if (bulk) {
        // A shared variant (e.g. z38) has several independent switches. Keep
        // their requests, but carry the current decision to the expanded set.
        draft.validate();
        for (const auto& [id,on]:changes) if (on && row.features.contains(id)) {
            for (const auto& [cap,value]:row.features.at(id).alternatives) {
                const auto& group=alternatives.at(cap);
                if (!group.shared || group.selected.empty() || !draft.modes.contains(cap)) continue;
                const auto& active=draft.modes.at(cap);
                if (active.providers.size()>1 && active.providers.contains(group.selected))
                    draft.mode_choices[draft.mode_keys.at(cap)]=group.selected;
            }
        }
    }
    return commit_selection(owner,draft,row,std::move(off),reset,false);
}

bool Model::commit_selection(HWND owner,Model& draft,const Row& row,std::set<std::string> off,bool,bool toggle_package) {
    split_groups(*this,draft,row,off);
    std::set<std::string> removed;
    for (const auto& [id,choice]:choices)
        if (!draft.choices.contains(id)) removed.insert(id);
    // Expand only unambiguous sources. Missing and ambiguous sources remain visible blockers.
    const auto require_package=[&](const std::string& id) {
        if (id=="base" || draft.choices.contains(id) || removed.contains(id)) return false;
        const Row* match=nullptr;
        for (const auto& candidate:draft.rows) if (candidate.package.id==id && candidate.can_enable()) {
            if (match) return false;
            match=&candidate;
        }
        if (!match) return false;
        draft.choices.emplace(id,Selection{match->source,match->package.digest});
        return true;
    };
    draft.validate();
    const auto locate=[&](std::string_view ref)->Row* {
        const auto sep=ref.rfind('.');
        const auto package=ref.substr(0,sep);
        if (package=="base") return &draft.base;
        for (auto& candidate:draft.rows)
            if (candidate.selected && candidate.package.id==package) return &candidate;
        return nullptr;
    };
    // Retain the direct choices so the preview can distinguish automatic additions.
    const auto direct=draft.feature_overrides;
    const auto direct_packages=draft.choices;
    // Find the transitive closure on a copy. Nothing reaches disk before confirmation.
    for (;;) {
        bool changed=false;
        for (const auto& candidate:draft.rows) if (candidate.selected) {
            const auto& pkg=candidate.package;
            auto deps=pkg.requires_ids;
            for (const auto& [id,min_version]:pkg.minimum_versions) deps.insert(deps.end(),id);
            if (std::ranges::any_of(deps,[&](const auto& id){return removed.contains(id);})) {
                draft.choices.erase(pkg.id);
                removed.insert(pkg.id);
                changed=true;
            } else for (const auto& id:deps) changed|=require_package(id);
        }
        if (changed) { draft.validate(); continue; }
        for (const auto& removed_row:rows) if (removed.contains(removed_row.package.id))
            for (const auto& [id,f]:removed_row.features) off.insert(removed_row.package.id+"."+id);
        for (const auto& [ref,e]:draft.plan.entries) {
            auto* parent=locate(ref);
            if (!parent || (!parent->features.at(e.id).requested && !e.bundled)) continue;
            const auto disable=[&] {
                if (off.insert(ref).second) {
                    draft.feature_overrides[{parent->package.id,parent->source}][e.id]=false;
                    changed=true;
                }
            };
            for (const auto& member:e.includes) {
                if (off.contains(member)) disable();
                else changed|=require_package(member.substr(0,member.rfind('.')));
            }
            if (off.contains(ref)) continue;
            for (const auto& need:e.needs) {
                auto candidates=workshop::parts(need,'+');
                if (std::ranges::any_of(candidates,[&](const auto& alt){
                    return !off.contains(alt) && managed::satisfied(draft.plan.entries,draft.plan.values,alt);
                })) continue;
                if (std::ranges::any_of(candidates,[&](const auto& alt) {
                    return off.contains(alt) || removed.contains(alt.substr(0,alt.rfind('.')));
                })) {
                    disable(); break;
                }
                if (candidates.size()!=1) continue; // Only the player chooses between candidates.
                changed|=require_package(need.substr(0,need.rfind('.')));
                auto* provider=locate(need);
                if (!provider || !draft.plan.entries.contains(need)) continue;
                const auto& id=draft.plan.entries.at(need).id;
                if (!provider->features.at(id).requested) {
                    draft.feature_overrides[{provider->package.id,provider->source}][id]=true;
                    changed=true;
                }
            }
        }
        if (!changed) break;
        split_groups(*this,draft,row,off);
        draft.validate();
    }
    for (auto& candidate:draft.rows) {
        const auto& before=rows.at(static_cast<std::size_t>(&candidate-draft.rows.data()));
        if (candidate.selected && (!before.selected || (toggle_package && &before==&row)) &&
            candidate.can_enable() && !authorize(draft,candidate,owner)) return false;
    }
    if (snapshot()==draft.snapshot()) return false;
    previous=snapshot();
    automatic_changes=0;
    for (const auto& [key,group]:draft.feature_overrides) {
        const auto before=direct.find(key);
        for (const auto& [id,on]:group)
            if (before==direct.end() || !before->second.contains(id) || before->second.at(id)!=on)
                ++automatic_changes;
    }
    for (const auto& [id,choice]:draft.choices) if (!direct_packages.contains(id)) ++automatic_changes;
    for (const auto& [id,choice]:direct_packages) if (!draft.choices.contains(id)) ++automatic_changes;
    choices.swap(draft.choices);
    consent.swap(draft.consent);
    mode_choices.swap(draft.mode_choices);
    feature_overrides.swap(draft.feature_overrides);
    validate();
    return true;
}

void Model::toggle(std::size_t index, HWND owner, bool disable) {
    const auto& row=rows.at(index);
    if (!saved) begin_preview();
    auto draft=*this;
    if (disable && row.selected) draft.choices.erase(row.package.id);
    else {
        if (!row.can_enable() || (row.selected && row.approved &&
            choices.at(row.package.id).digest==row.package.digest)) return;
        draft.choices[row.package.id]={row.source,row.package.digest};
    }
    commit_selection(owner,draft,row,{},false,true);
}

void Model::choose_large_address_aware(bool enabled) {
    automatic_changes=0;
    if (saved) previous=snapshot();
    const bool old_laa = large_address_aware;
    const auto previous_override = large_address_aware_override;
    large_address_aware = enabled;
    large_address_aware_override = enabled;
    try { if (!saved) save_feature_preferences(); }
    catch (...) { large_address_aware = old_laa; large_address_aware_override = previous_override; throw; }
}

bool Model::ready() const {
    return base.problem.empty() && std::ranges::none_of(rows, [](const Row& row) { return row.selected && !row.problem.empty(); });
}

void Model::stage(WorkshopSession& session) const {
    if (!ready()) throw std::runtime_error("Resolve the selected package conflicts before starting");
    std::vector<const Row*> selected;
    for (const auto& row : rows) if (row.selected) selected.push_back(&row);
    // Keep launch order independent of the visible names and distribution source.
    std::ranges::sort(selected, {}, [](const Row* row) { return row->package.id; });
    for (const auto* row : selected) {
        log.write("MOD_MANAGER selected " + row->package.id + " " + row->package.version + " " + row->source);
        auto staged=row->package;
        auto overrides=launch_overrides(*row);
        for (auto& [id,on]:staged.plugins) if (row->features.contains(id)) {
            on=row->features.at(id).effective;
            staged.fixes.erase(id);
            overrides.erase(id);
        }
        session.add(staged, approval_state(*this, *row), overrides);
    }
    auto launch_plan=plan;
    if (std::ranges::any_of(bhs_order,&automatic_scripts::Entry::enabled))
        std::ranges::copy_if(bhs_order,std::back_inserter(launch_plan.scripts),[](const auto& entry) {
            return entry.path.empty() || entry.enabled;
        });
    launch_plan.put(session.plan());
    auto validation=config;
    apply_managed_plan(validation,&session.plan());
    session.publish();
}

#include "manager_recovery.hpp"

} // namespace rf::manager

namespace rf {
bool manage_mods(const std::filesystem::path& installation, const std::filesystem::path& game,
                 const std::filesystem::path& log_path, const std::filesystem::path& profile, const Config& config, Log& log,
                 bool no_workshop, std::wstring_view failure, Handle& guard, WorkshopSession& session, bool& large_address_aware) {
    const auto state = manager::install_state(installation);
    if (!guard) {
        const auto name = L"Local\\RONModBase.Manager." + state.filename().wstring();
        // Keep this named object alive through the game and any managed restart.
        SetLastError(ERROR_SUCCESS);
        Handle lock(CreateMutexW(nullptr, FALSE, name.c_str()));
        const auto error = GetLastError();
        if (!lock) throw std::runtime_error("Cannot open the launcher settings lock");
        if (error == ERROR_ALREADY_EXISTS)
            throw std::runtime_error("RONModBase is already running for this installation");
        guard = std::move(lock);
    }
    // Keep Auto independent of the language passed to a previous game process on retry.
    static const bool german = rf::launcher_german();
    manager::Model model{installation, game, log_path, state, config, log, no_workshop, german};
    model.large_address_aware = large_address_aware;
    model.message = failure;
    model.profile = profile;
    model.read();
    model.read_feature_preferences();
    model.scan();
    model.begin_preview();
    auto action = manager::Action::manage;
    if (manager::needs_recovery(model)) {
        action = manager::offer_recovery(model, failure);
    } else if (!manager::pending_share.empty()) {
        auto packet=std::move(manager::pending_share);
        manager::pending_share.clear();
        try {
            if (model.accept_host(packet,manager::pending_full)) action=manager::Action::play;
        } catch (const std::exception& e) { model.message=manager::wide(e.what()); }
    } else if (failure.empty() && model.quick && model.ready()) action = manager::show_countdown(model);
    for (;;) {
        if (action == manager::Action::manage) action = manager::show_manager(model);
        if (action == manager::Action::cancel) return false;
        if (action == manager::Action::base_only) {
            auto base_only=model;
            base_only.choices.clear();
            base_only.bhs_order={{}};
            base_only.validate();
            if (!base_only.ready()) { action=manager::Action::manage; continue; }
            WorkshopSession staged;
            base_only.stage(staged);
            manager::playing=std::make_unique<manager::Model>(base_only);
            manager::one_shot = true;
            session=std::move(staged);
            large_address_aware=model.large_address_aware;
            SetEnvironmentVariableW(L"RONMODBASE_LANG", model.german ? L"de" : L"en");
            return true;
        }
        try {
            WorkshopSession staged;
            model.stage(staged);
            manager::playing=std::make_unique<manager::Model>(model);
            manager::one_shot = false;
            session = std::move(staged);
            large_address_aware = model.large_address_aware;
            SetEnvironmentVariableW(L"RONMODBASE_LANG", model.german ? L"de" : L"en");
            return true;
        } catch (const std::exception& error) {
            log.write("MOD_MANAGER stage rejected: " + std::string(error.what()));
            model.message = manager::wide(error.what());
            model.scan();
            action = manager::Action::manage;
        }
    }
}
}
