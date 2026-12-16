#include "workshop.hpp"
#include "mods/workshop_discovery.hpp"
#include <shlobj.h>
#include <algorithm>
#include <functional>
#include <iostream>
#include <memory>
#include <set>
#include <winerror.h>

namespace rf {
namespace {
namespace fs = std::filesystem;
}

fs::path workshop_state() {
    PWSTR local{};
    const auto status = SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local);
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> path(local, &CoTaskMemFree);
    if (FAILED(status) || !path) throw std::runtime_error("Cannot locate local application data");
    return fs::path(path.get()) / L"RONModBase" / L"Workshop";
}

namespace {
std::optional<workshop::Package> inspect_item(const workshop::InstalledItem& item) {
    if (auto package = workshop::inspect(item.id, item.folder)) return package;
    // Some RoN authors publish an outer delivery folder around the mod.
    std::optional<workshop::Package> found;
    for (const auto& entry : fs::directory_iterator(item.folder)) {
        const DWORD flags = GetFileAttributesW(entry.path().c_str());
        if (flags == INVALID_FILE_ATTRIBUTES || !(flags & FILE_ATTRIBUTE_DIRECTORY) ||
            (flags & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        auto inner = workshop::inspect(item.id, entry.path());
        if (!inner) continue;
        if (found) throw std::runtime_error("Multiple native manifests in one Workshop item");
        found = std::move(inner);
    }
    return found;
}

void report(Log& log, std::string message) {
    message = "WORKSHOP " + message;
    log.write(message);
    std::cout << message << '\n';
}

bool confirm(const workshop::Package& package) {
    const auto wide = [](std::string_view text) { return std::wstring(text.begin(), text.end()); };
    const auto text = L"Enable " + wide(package.id) + L" " + wide(package.version) +
        L" from Workshop item " + wide(package.item_id) +
        L"?\n\nThis grants this version permission to run native code in your game. "
        L"Choose Yes only if you trust the publisher."
        L"\n\nSHA-256: " + wide(package.digest);
    return MessageBoxW(nullptr, text.c_str(), L"RONModBase - Workshop plugin",
                       MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
}

template<class T, std::size_t N>
void copy_text(T (&target)[N], std::basic_string_view<T> text) {
    if (text.size() >= N) throw std::runtime_error("Workshop selection exceeds launcher path or ID limit");
    std::ranges::copy(text, target);
}
}

std::vector<workshop::Package> discover_native_workshop(const fs::path& game, Log& log,
    std::vector<std::pair<std::string, std::string>>* rejected) {
    std::vector<workshop::Package> packages;
    for (const auto& item : workshop::discover(game, log)) {
        try {
            if (auto package = inspect_item(item)) packages.push_back(std::move(*package));
        } catch (const std::exception& error) {
            report(log, "rejected item=" + item.id + " reason=" + error.what());
            if (rejected) rejected->emplace_back(item.id, error.what());
        }
    }
    return packages;
}

void WorkshopSession::add(const workshop::Package& package, const fs::path& state,
                          const std::map<std::string, bool, std::less<>>& overrides) {
    for (const auto& [id, value] : overrides)
        if (!package.fixes.contains(id))
            throw std::runtime_error("Native add-on does not declare option " + id);

    if (!plan_) plan_ = std::make_unique<WorkshopPlan>();
    auto& plan = *plan_;
    const auto enabled = [](const auto& entry) { return entry.second; };
    const auto enabled_count = std::ranges::count_if(package.plugins, enabled);
    if (!enabled_count) return;
    if (static_cast<std::size_t>(enabled_count) > plan.plugins.size() - plan.plugin_count ||
        package.fixes.size() > plan.options.size() - plan.option_count)
        throw std::runtime_error("Native add-on selection exceeds the plugin or setting limit");

    auto staged = workshop::stage(package, state);
    const auto directory = staged.plugins.wstring();
    const auto number = static_cast<std::uint32_t>(packages_.size() + 1);
    auto plugin_index = plan.plugin_count;
    auto option_index = plan.option_count;
    for (const auto& entry : package.plugins) {
        if (!enabled(entry)) continue;
        auto& plugin = plan.plugins[plugin_index++];
        plugin = {};
        copy_text(plugin.id, std::string_view(entry.first));
        copy_text(plugin.directory, std::wstring_view(directory));
        plugin.package = number;
    }
    for (const auto& [id, value] : package.fixes) {
        auto& option = plan.options[option_index++];
        option = {};
        copy_text(option.id, std::string_view(id));
        option.package = number;
        const auto choice = overrides.find(id);
        if (choice == overrides.end())
            option.mode = value ? WorkshopOptionMode::package_enabled : WorkshopOptionMode::package_disabled;
        else
            option.mode = choice->second ? WorkshopOptionMode::launcher_enabled : WorkshopOptionMode::launcher_disabled;
    }
    packages_.push_back(std::move(staged));
    plan.plugin_count = plugin_index;
    plan.option_count = option_index;
}

void WorkshopSession::publish() {
    if (!plan_ || (!plan_->plugin_count && !plan_->rules_size)) return;
    mapping_ = Handle(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(WorkshopPlan), nullptr));
    if (!mapping_) throw std::runtime_error("Cannot create approved native add-on mapping");
    std::unique_ptr<WorkshopPlan, decltype(&UnmapViewOfFile)> view(
        static_cast<WorkshopPlan*>(MapViewOfFile(mapping_.get(), FILE_MAP_WRITE, 0, 0, sizeof(WorkshopPlan))),
        &UnmapViewOfFile);
    if (!view) throw std::runtime_error("Cannot populate approved native add-on mapping");
    *view = *plan_;
}

bool WorkshopSession::prepare(const WorkshopRequest& request, const fs::path& game, const Config& config, Log& log) {
    if (request.action == WorkshopAction::disabled) return true;
    const auto selection = utf8(request.selection);
    if (request.action == WorkshopAction::revoke) {
        workshop::revoke(selection, workshop_state());
        report(log, "revoked item=" + selection);
        return false;
    }

    std::vector<workshop::Package> installed;
    fs::path state;
    try {
        installed = discover_native_workshop(game, log);
        state = workshop_state();
    } catch (const std::exception& error) {
        if (request.action != WorkshopAction::start) throw;
        report(log, "unavailable reason=" + std::string(error.what()));
        return true;
    }

    struct Candidate {
        workshop::Package package;
        bool approved;
    };
    std::vector<Candidate> candidates;
    for (auto& package : installed) {
        try {
            const bool approved = workshop::is_approved(package, state);
            candidates.push_back({std::move(package), approved});
        } catch (const std::exception& error) {
            report(log, "rejected item=" + package.item_id + " reason=" + error.what());
        }
    }

    if (candidates.empty() && request.action == WorkshopAction::status)
        report(log, "no native packages in completed subscriptions");

    std::map<std::string, unsigned, std::less<>> package_ids, plugin_ids, option_ids;
    std::set<std::string, std::less<>> local_plugins;
    for (const auto& [id, enabled] : config.plugins)
        if (enabled) local_plugins.insert(id);
    const auto claim = [&](const workshop::Package& package) {
        ++package_ids[package.id];
        for (const auto& [id, enabled] : package.plugins)
            if (enabled) ++plugin_ids[id];
        for (const auto& option : package.fixes) ++option_ids[option.first];
    };
    const auto needs_manager = [&](const workshop::Package& package) {
        return request.action == WorkshopAction::start &&
            (!package.rules.empty() || !package.minimum_versions.empty() || !package.requires_ids.empty() || !package.conflicts.empty() ||
             !package.claims.empty() || !package.prerequisites.empty());
    };
    for (const auto& candidate : candidates)
        if (candidate.approved && !needs_manager(candidate.package)) claim(candidate.package);

    // An unsolicited second copy cannot displace an already approved package.
    std::ranges::stable_sort(candidates, std::greater<>{}, &Candidate::approved);
    bool approved_request = false;
    for (const auto& candidate : candidates) {
        const auto& package = candidate.package;
        const auto description = " item=" + package.item_id + " package=" + package.id +
            " version=" + package.version + " digest=" + package.digest;
        if (!package.compatible()) {
            report(log, "incompatible" + description + " build=" + std::to_string(package.game_build) +
                " sdk=" + std::to_string(package.sdk_abi));
            continue;
        }
        const unsigned own_claim = candidate.approved ? 1u : 0u;
        if (needs_manager(package)) {
            report(log, "requires_mod_manager" + description);
            continue;
        }
        const bool plugin_conflict = std::ranges::any_of(package.plugins, [&](const auto& plugin) {
            return plugin.second && (local_plugins.contains(plugin.first) || plugin_ids[plugin.first] > own_claim);
        });
        const bool option_conflict = std::ranges::any_of(package.fixes, [&](const auto& option) {
            return option_ids[option.first] > own_claim;
        });
        if (package_ids[package.id] > own_claim || plugin_conflict || option_conflict) {
            report(log, "conflict" + description);
            continue;
        }

        try {
            bool approved = candidate.approved;
            if (request.action == WorkshopAction::approve && selection == package.item_id + "=" + package.digest) {
                workshop::approve(package, state);
                approved_request = approved = true;
            }
            report(log, std::string(approved ? "approved" : "pending_approval") + description);
            if (request.action != WorkshopAction::start) continue;
            if (!approved) {
                if (!confirm(package)) continue;
                workshop::approve(package, state);
                claim(package);
            }

            add(package, state);
            report(log, "selected" + description);
        } catch (const std::exception& error) {
            report(log, "rejected" + description + " reason=" + error.what());
        }
    }
    if (request.action == WorkshopAction::approve && !approved_request)
        throw std::runtime_error("Workshop approval requires the current compatible item ID and exact digest");
    if (request.action != WorkshopAction::start) return false;
    publish();
    return true;
}
}
