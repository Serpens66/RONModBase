#include "manager_ui.hpp"

#include "core/features.hpp"
#include "fixes/additive_mods/rules.hpp"
#include <algorithm>
#include <fstream>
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

fs::path install_state(const fs::path& installation) {
    auto key = fs::canonical(installation).wstring();
    CharLowerBuffW(key.data(), static_cast<DWORD>(key.size()));
    const auto bytes = utf8(key);
    return workshop_state().parent_path() / L"Launcher" /
        sha256({reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()});
}

fs::path approval_state(const Model& model, const Row& row) {
    return row.package.local ? model.state : workshop_state();
}

void add_problem(Row& row, std::wstring_view message) {
    if (!row.problem.empty()) row.problem += L"\r\n";
    row.problem += message;
}
fs::path feature_preferences(const Model& model) {
    auto profile = fs::absolute(model.profile.empty() ? model.installation / L"RONModBase.ini" :
                                model.profile).lexically_normal().wstring();
    CharLowerBuffW(profile.data(), static_cast<DWORD>(profile.size()));
    const auto path = utf8(profile);
    return model.state / (L"Features-" + wide(sha256({
        reinterpret_cast<const std::uint8_t*>(path.data()), path.size()})) + L".ini");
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
    return wide(capability);
}

std::wstring mode_name(std::string_view mode) {
    if (mode == "cbp_alpha11") return L"CBP Alpha 11";
    if (mode == "mixed_multiply_high") return L"New Worlds Mixed";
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
        std::ranges::any_of(package.plugins, [](const auto& entry) { return entry.second; });
}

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
    quick = quick_value;
}

void Model::save() const {
    std::ostringstream content;
    content << "[launcher]\r\nquick_start=" << (quick ? "true" : "false") << "\r\n\r\n[enabled]\r\n";
    for (const auto& [id, choice] : choices)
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
    std::optional<bool> laa;
    while (std::getline(input, line)) {
        if (line.ends_with('\r')) line.pop_back();
        std::istringstream fields(line);
        std::string type, first, second, feature, value, extra;
        if (!(fields >> type >> first >> second)) return;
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
    if (laa) { large_address_aware = *laa; large_address_aware_override = *laa; }
    feature_overrides.swap(overrides);
    mode_choices.swap(choices_by_mode);
}

void Model::save_feature_preferences() const {
    std::ostringstream content;
    content << "format=1\r\n";
    if (large_address_aware_override)
        content << "engine large_address_aware " << (*large_address_aware_override ? "true" : "false") << "\r\n";
    for (const auto& [key, values] : feature_overrides)
        for (const auto& [id, value] : values)
            content << "feature " << key.first << ' ' << key.second << ' ' << id << ' ' <<
                (value ? "true" : "false") << "\r\n";
    for (const auto& [capability, mode] : mode_choices)
        content << "mode " << capability << ' ' << mode << "\r\n";
    atomic_preferences(feature_preferences(*this), content.str());
}

void Model::edit_features(const Row& row, const FeatureOverrides& changes, bool reset) {
    if (!reset && changes.empty()) return;
    auto previous = feature_overrides;
    const auto key = std::pair(row.package.id, row.source);
    if (reset) feature_overrides.erase(key);
    for (const auto& [id, value] : changes)
        if (row.package.fixes.contains(id)) feature_overrides[key].insert_or_assign(id, value);
    try { save_feature_preferences(); }
    catch (...) {
        feature_overrides.swap(previous);
        throw;
    }
    validate();
}

void Model::choose_mode(std::string_view capability, std::string_view mode) {
    const auto active = modes.find(capability);
    if (active == modes.end() || !active->second.providers.contains(mode)) return;
    auto previous = mode_choices;
    mode_choices.insert_or_assign(std::string(capability), std::string(mode));
    try { save_feature_preferences(); }
    catch (...) {
        mode_choices.swap(previous);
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
        if (!row.approved || choice->second.digest != row.package.digest)
            add_problem(row, t(L"Confirm this version before playing.", L"Bestätige vor dem Spielen diese Version."));
        selected.emplace(row.package.id, &row);
        for (const auto& [plugin, enabled] : row.package.plugins) {
            if (!enabled) continue;
            const auto legacy = config.plugins.find(plugin);
            if (legacy != config.plugins.end() && legacy->second)
                add_problem(row, t(L"The profile also enables plugin ", L"Das Profil aktiviert ebenfalls Plugin ") + wide(plugin));
            const auto [other, unique] = plugins.emplace(plugin, &row);
            if (!unique) {
                add_problem(row, t(L"Duplicate plugin ", L"Doppeltes Plugin ") + wide(plugin) + L" (" + other->second->name + L")");
                add_problem(*other->second, t(L"Duplicate plugin ", L"Doppeltes Plugin ") + wide(plugin) + L" (" + row.name + L")");
            }
        }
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
            if (!selected.contains(required))
                add_problem(*row, t(L"Requires active package ", L"Benötigt das aktive Paket ") + wide(required));
        }
        for (const auto& conflict : row->package.conflicts) {
            if (const auto other = selected.find(conflict); other != selected.end()) {
                add_problem(*row, t(L"Incompatible with ", L"Inkompatibel mit ") + other->second->name);
                add_problem(*other->second, t(L"Incompatible with ", L"Inkompatibel mit ") + row->name);
            }
        }
    }
    for (const auto& [id, row] : selected) {
        if (!row->can_enable()) continue;
        for (const auto& [feature, claim] : row->package.claims)
            if (row->features.at(feature).requested) {
                auto& providers = modes[claim.capability].providers[claim.mode];
                if (std::ranges::find(providers, row->name) == providers.end()) providers.push_back(row->name);
            }
    }
    for (auto& [capability, mode] : modes) {
        const auto choice = mode_choices.find(capability);
        if (mode.providers.size() == 1) mode.selected = mode.providers.begin()->first;
        else if (choice != mode_choices.end() && mode.providers.contains(choice->second))
            mode.selected = choice->second;
    }
    for (const auto& [id, row] : selected) {
        if (!row->can_enable()) continue;
        for (const auto& [feature, claim] : row->package.claims) {
            auto& status = row->features.at(feature);
            if (!status.requested) continue;
            const auto& choice = modes.at(claim.capability).selected;
            if (choice == claim.mode) continue;
            status.effective = false;
            if (choice.empty()) {
                status.reason = t(L"Conflicting modes for ", L"Unvereinbare Modi für ") +
                    capability_name(*this, claim.capability) +
                    t(L". Choose a mode before playing.", L". Wähle vor dem Spielen einen Modus.");
                add_problem(*row, status.reason);
            } else {
                status.reason = t(L"Suspended. Selected mode is ", L"Ausgesetzt. Gewählter Modus ist ") +
                    mode_name(choice) + L".";
            }
        }
        for (const auto& [feature, requirement] : row->package.prerequisites) {
            auto& status = row->features.at(feature);
            if (!status.requested) continue;
            const auto mode = modes.find(requirement.capability);
            if (mode != modes.end() && mode->second.selected == requirement.mode) continue;
            status.effective = false;
            status.reason = t(L"Suspended. Requires ", L"Ausgesetzt. Benötigt ") +
                mode_name(requirement.mode) + L".";
        }
    }
}

void Model::toggle(std::size_t index, HWND owner, bool disable) {
    auto& row = rows.at(index);
    const auto old = choices.find(row.package.id);
    const bool changed = row.selected && row.can_enable() &&
        !row.package.digest.empty() && (!row.approved || old->second.digest != row.package.digest);
    if (row.selected && disable) {
        auto previous = choices.extract(old);
        try { save(); }
        catch (...) { choices.insert(std::move(previous)); throw; }
        if (row.missing) rows.erase(rows.begin() + index);
        validate();
        return;
    }
    if (!row.can_enable() || (row.selected && !changed)) return;
    const auto prompt = row.name + L" " + wide(row.package.version) +
        t(L"\r\n\r\nEnable native code from this publisher?\r\n\r\nSHA-256: ",
          L"\r\n\r\nNativen Code dieses Herausgebers aktivieren?\r\n\r\nSHA-256: ") + wide(row.package.digest);
    if (MessageBoxW(owner, prompt.c_str(), L"RONModBase", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
        return;
    workshop::approve(row.package, approval_state(*this, row));
    row.approved = true;
    auto previous = choices.extract(row.package.id);
    choices.insert_or_assign(row.package.id, Selection{row.source, row.package.digest});
    try { save(); }
    catch (...) {
        choices.erase(row.package.id);
        if (previous) choices.insert(std::move(previous));
        throw;
    }
    validate();
}

void Model::choose_large_address_aware(bool enabled) {
    const bool previous = large_address_aware;
    const auto previous_override = large_address_aware_override;
    large_address_aware = enabled;
    large_address_aware_override = enabled;
    try { save_feature_preferences(); }
    catch (...) { large_address_aware = previous; large_address_aware_override = previous_override; throw; }
}

bool Model::ready() const {
    return std::ranges::none_of(rows, [](const Row& row) { return row.selected && !row.problem.empty(); });
}

void Model::stage(WorkshopSession& session) const {
    if (!ready()) throw std::runtime_error("Resolve the selected package conflicts before starting");
    std::vector<const Row*> selected;
    for (const auto& row : rows) if (row.selected) selected.push_back(&row);
    // Keep launch order independent of the visible names and distribution source.
    std::ranges::sort(selected, {}, [](const Row* row) { return row->package.id; });
    for (const auto* row : selected) {
        log.write("MOD_MANAGER selected " + row->package.id + " " + row->package.version + " " + row->source);
        session.add(row->package, approval_state(*this, *row), launch_overrides(*row));
    }
    session.publish();
}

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
    const bool german = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_GERMAN;
    manager::Model model{installation, game, log_path, state, config, log, no_workshop, german};
    model.large_address_aware = large_address_aware;
    model.message = failure;
    model.profile = profile;
    model.read();
    model.read_feature_preferences();
    model.scan();
    auto action = manager::Action::manage;
    if (failure.empty() && model.quick && model.ready()) action = manager::show_countdown(model);
    for (;;) {
        if (action == manager::Action::manage) action = manager::show_manager(model);
        if (action == manager::Action::cancel) return false;
        if (action == manager::Action::base_only) { large_address_aware = model.large_address_aware; return true; }
        try {
            WorkshopSession staged;
            model.stage(staged);
            session = std::move(staged);
            large_address_aware = model.large_address_aware;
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
