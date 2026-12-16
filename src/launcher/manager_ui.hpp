#pragma once

#include "manager.hpp"
#include <map>
#include <optional>

namespace rf::manager {
struct Selection {
    std::string source, digest;
};
using FeatureOverrides = std::map<std::string, bool, std::less<>>;

struct FeaturePreview {
    bool inherited{}, requested{}, effective{};
    std::wstring reason;
};
struct ModePreview {
    std::map<std::string, std::vector<std::wstring>, std::less<>> providers;
    std::string selected;
};

struct Row {
    workshop::Package package;
    std::string source;
    std::wstring name, note, problem;
    bool selected{}, missing{}, approved{};
    std::map<std::string, FeaturePreview, std::less<>> features;
    bool can_enable() const;
};

struct Model {
    const std::filesystem::path installation, game, log_path, state;
    const Config& config;
    Log& log;
    const bool no_workshop, german;
    bool quick{};
    bool large_address_aware{config.large_address_aware};
    std::optional<bool> large_address_aware_override;
    std::wstring message;
    std::map<std::string, Selection, std::less<>> choices;
    std::vector<Row> rows;
    std::filesystem::path profile;
    std::map<std::pair<std::string, std::string>, FeatureOverrides> feature_overrides;
    std::map<std::string, std::string, std::less<>> mode_choices;
    std::map<std::string, ModePreview, std::less<>> modes;

    const wchar_t* t(const wchar_t* english, const wchar_t* deutsch) const;
    void read();
    void save() const;
    void scan();
    void validate();
    void read_feature_preferences();
    void save_feature_preferences() const;
    void edit_features(const Row& row, const FeatureOverrides& changes, bool reset);
    void choose_mode(std::string_view capability, std::string_view mode);
    void choose_large_address_aware(bool enabled);
    FeatureOverrides launch_overrides(const Row& row) const;
    void toggle(std::size_t row, HWND owner, bool disable = false);
    bool ready() const;
    void stage(WorkshopSession& session) const;
};

std::wstring wide(std::string_view text);
std::wstring capability_name(const Model& model, std::string_view capability);
std::wstring mode_name(std::string_view mode);
std::wstring feature_name(const Model& model, std::string_view feature);
enum class Action { cancel, play, manage, base_only };
Action show_manager(Model& model);
Action show_countdown(const Model& model);
}
