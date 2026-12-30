#pragma once

#include "manager.hpp"
#include "core/managed_plan.hpp"
#include <map>
#include <set>
#include "mods/mod_settings.hpp"
#include <optional>

namespace rf::manager {
std::filesystem::path install_state(const std::filesystem::path& installation);
struct Selection {
    std::string source, digest;
    bool operator==(const Selection&) const = default;
};
using FeatureOverrides = std::map<std::string, bool, std::less<>>;

// Two spaces after the opening sentence separate the list summary from the player guide.
inline std::wstring player_help(std::wstring text, bool compact = false) {
    const auto end = text.find(L".  ");
    if (end != text.npos && end + 3 < text.size()) {
        if (compact) text.resize(end + 1);
        else text.replace(end + 1, 2, L"\r\n");
    }
    return text;
}

struct ValuePreview {
    std::wstring name, value, help;
    std::optional<additive_mods::NetworkMode> network_mode;
};

struct FeaturePreview {
    bool inherited{}, requested{}, effective{};
    std::wstring reason;
    std::wstring name, category, description, details;
    bool networked{}, bundled{}, blocking{};
    std::vector<std::string> includes, parents;
    std::map<std::string,std::string,std::less<>> alternatives;
};
struct ModePreview {
    std::map<std::string, std::vector<std::wstring>, std::less<>> providers;
    std::string selected;
    std::map<std::string,std::vector<std::string>,std::less<>> members;
    std::string capability, token;
    bool pending{}, shared{};
};

struct Row {
    workshop::Package package;
    std::string source;
    std::wstring name, note, problem;
    bool selected{}, missing{}, approved{};
    std::map<std::string, FeaturePreview, std::less<>> features;
    std::vector<ValuePreview> values;
    std::set<std::size_t> invalid_values;
    bool can_enable() const;
};

struct Model {
    const std::filesystem::path installation, game, log_path, state;
    const Config& config;
    Log& log;
    const bool no_workshop;
    bool german;
    const bool automatic_german{german};
    enum class Language { automatic, english, deutsch };
    Language language{Language::automatic};
    void set_language(Language value) {
        language = value;
        german = value == Language::automatic ? automatic_german : value == Language::deutsch;
    }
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

    decltype(modes) alternatives;
    bool select_variant(HWND owner,const Row&,std::string_view capability,std::string_view mode);
    Row base;
    managed::Plan plan;
    std::map<std::string,std::string,std::less<>> mode_keys;
    automatic_scripts::Order bhs_order{{}};
    struct Snapshot {
        std::wstring name;
        decltype(Model::choices) selection;
        decltype(Model::feature_overrides) switches;
        decltype(Model::mode_choices) decisions;
        std::optional<bool> laa;
        mod_settings::DraftValues values;
        std::set<std::tuple<std::string,std::string,std::string>> consent;
        automatic_scripts::Order bhs_order{{}};
        bool operator==(const Snapshot&) const = default;
    };
    std::wstring active_profile{L"Standard"};
    mod_settings::DraftValues values, editing;
    decltype(Snapshot::consent) consent;
    std::optional<Snapshot> saved, previous;
    std::map<std::pair<std::string,std::string>,FeatureOverrides> baseline;
    std::size_t automatic_changes{};
    void remember_baseline();
    Snapshot snapshot() const;
    void restore(const Snapshot& snapshot);
    void begin_preview();
    void undo();
    bool can_undo() const { return previous.has_value(); }
    void discard();
    bool dirty() const { return saved && *saved != snapshot(); }
    bool changed(const Row&,std::string_view) const;
    std::size_t change_count() const;
    std::wstring changes() const;
    bool apply(HWND owner);
    std::vector<std::wstring> profiles() const;
    std::vector<std::wstring> switch_presets(const Row&) const;
    void save_switch_preset(const Row&,const std::wstring& name) const;
    void load_switch_preset(const Row&,const std::wstring& name);
    void delete_switch_preset(const Row&,const std::wstring& name) const;
    void load_profile(const std::wstring& name, HWND owner=nullptr);
    bool preview_profile(Snapshot profile_data, HWND owner);
    std::string recovery_snapshot() const;
    bool restore_recovery(HWND owner,const std::filesystem::path& file);
    void new_profile(const std::wstring& name);
    bool save_as(HWND owner,const std::wstring& name);
    void rename_profile(const std::wstring& name);
    void delete_profile(HWND owner=nullptr);
    bool trusted(const Row& row) const;
    mod_settings::DraftValues* edit_values() { editing=values; return &editing; }
    void finish_values();
    std::wstring last_report() const;
    std::pair<std::size_t,std::size_t> group_counts(const Row&,std::string_view) const;
    bool bulk_protected(const Row&,const std::string&) const;
    bool group_edit(HWND,const Row&,std::string_view,bool);
    bool confirm_edit(HWND owner, const Row&, const FeatureOverrides&, bool reset, bool bulk=false);
    const wchar_t* t(const wchar_t* english, const wchar_t* deutsch) const;
    bool commit_selection(HWND, Model&, const Row&, std::set<std::string>, bool reset, bool toggle_package);
    void read();
    void save() const;
    void scan();
    void validate();
    void resolve_rules();
    void read_feature_preferences();
    void save_feature_preferences() const;
    void edit_features(const Row& row, const FeatureOverrides& changes, bool reset);
    void choose_mode(std::string_view capability, std::string_view mode);
    void choose_large_address_aware(bool enabled);
    FeatureOverrides launch_overrides(const Row& row) const;
    void toggle(std::size_t row, HWND owner, bool disable = false);
    bool ready() const;
    std::string share(bool full) const;
    void receive(std::string_view packet,bool full);
    bool accept_host(std::string_view packet,bool full);
    void stage(WorkshopSession& session) const;
};

// Disabled installations keep independent choices, even if a different
// source with the same package ID is active.
template<class M,class R>
R* group_owner(M& model,R& origin,const std::string& ref) {
    const auto id=ref.substr(0,ref.rfind('.'));
    if (origin.package.id==id) return &origin;
    if (!origin.selected) return nullptr;
    if (id=="base") return &model.base;
    for (auto& row:model.rows) if (row.selected && row.package.id==id) return &row;
    return nullptr;
}

std::wstring wide(std::string_view text);
std::wstring capability_name(const Model& model, std::string_view capability);
std::wstring mode_name(const Model& model, std::string_view mode);
std::wstring feature_name(const Model& model, std::string_view feature);
enum class Action { cancel, play, manage, base_only };
bool confirm_trust(HWND,const Row&,bool german);
Action show_manager(Model& model);
inline std::unique_ptr<Model> playing;
inline std::string pending_share;
inline bool pending_full{};
Action show_countdown(const Model& model);
}
