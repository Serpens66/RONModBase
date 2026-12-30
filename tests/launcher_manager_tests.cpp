#include "launcher/manager_ui.hpp"
#include "launcher/lobby_panel.hpp"
#include "core/launcher_language.hpp"
#include <RoNFixes/plugins.h>

#include <algorithm>
#include <fstream>
#include <iostream>
#include <set>
#include <span>
#include <bit>

namespace rf::manager {
bool accept_changes{};
bool confirm_trust(HWND,const Row&,bool) { return accept_changes; }
Action show_manager(Model&) { throw std::logic_error("Unexpected interactive manager"); }
Action show_countdown(const Model&) { throw std::logic_error("Unexpected interactive countdown"); }
}

namespace {
namespace fs = std::filesystem;
using rf::manager::Model;
using rf::manager::Row;

struct TestRoot {
    fs::path path = fs::temp_directory_path() /
        (L"ronmodbase-manager-tests-" + std::to_wstring(GetCurrentProcessId()) +
         L"-" + std::to_wstring(GetTickCount64()));
    TestRoot() {
        if (!fs::create_directory(path)) throw std::runtime_error("Cannot create unique test directory");
    }
    ~TestRoot() { std::error_code error; fs::remove_all(path, error); }
};

void expect(bool check, const char* message) {
    if (!check) throw std::runtime_error(message);
}

Row row(std::string id, std::string source, std::string plugin) {
    rf::workshop::Package package;
    package.id = std::move(id);
    package.version = "1.0.0";
    package.game_build = 14787288;
    package.sdk_abi = 1;
    package.digest.assign(64, 'a');
    package.plugins.emplace(std::move(plugin), true);
    auto name = rf::manager::wide(package.id);
    return {std::move(package), std::move(source), std::move(name), {}, {}, false, false, true};
}

void test_selection(Model& model) {
    auto zip = row("example.zip", "local", "zip_plugin");
    auto workshop_copy = row("example.zip", "workshop:123", "zip_plugin");
    auto dependency = row("example.dependency", "local", "dep_plugin");
    zip.package.requires_ids.emplace_back("example.dependency");
    model.rows = {zip, workshop_copy, dependency};
    model.choices = {{zip.package.id, {zip.source, zip.package.digest}}};
    model.validate();
    expect(!model.ready() && model.rows[0].selected && !model.rows[1].selected &&
        model.rows[0].problem.contains(L"Requires"), "Missing dependency did not block the selected source");

    model.choices.emplace(dependency.package.id, rf::manager::Selection{dependency.source, dependency.package.digest});
    model.validate();
    expect(model.ready(), "Matching source and active required package should be ready");

    model.rows[2].package.conflicts.push_back(zip.package.id);
    model.validate();
    expect(!model.ready() && model.rows[0].problem.contains(L"Incompatible") &&
        model.rows[2].problem.contains(L"Incompatible"), "Declared conflict must be shown on both rows");
    model.rows[2].package.conflicts.clear();

    model.rows[2].package.plugins.emplace("zip_plugin", true);
    model.validate();
    expect(!model.ready() && model.rows[0].problem.contains(L"Duplicate plugin") &&
        model.rows[2].problem.contains(L"Duplicate plugin"), "Active DLL duplicates must block both owners");
    model.rows[2].package.plugins.erase("zip_plugin");

    model.rows[0].package.digest.assign(64, 'b');
    model.validate();
    expect(!model.ready() && model.rows[0].problem.contains(L"Confirm"), "Changed version must be confirmed again");
    model.rows[0].package.digest = zip.package.digest;

    model.rows[2].package.plugins.at("dep_plugin") = false;
    model.validate();
    expect(!model.ready() && !model.rows[2].can_enable(), "Empty effective package must not satisfy a dependency");
}

void select_all(Model& model) {
    for (const auto& row : model.rows)
        model.choices.insert_or_assign(row.package.id, rf::manager::Selection{row.source, row.package.digest});
    model.validate();
}

void test_rule_edits(const fs::path& root, rf::Log& log) {
    rf::Config cfg;
    Model model{root, {}, {}, root, cfg, log, true, false};
    model.profile = root / "rules.ini";
    auto app = row("example.client", "local", "client_plugin");
    auto lib = row("example.library", "local", "library_plugin");
    const auto add = [](Row& target, std::string id, std::string suffix) {
        target.package.fixes.emplace(id, false);
        target.package.rules.emplace(id, rf::workshop::parse_rule(
            "Test|Test|" + id + "|" + id + "|required" + suffix));
    };
    add(app, "profile", "||subgroup");
    add(app, "subgroup", "||member");
    add(app, "member", "|example.library.service");
    add(lib, "service", "|base.mod_observation");
    add(lib, "alternative", "|base.mod_observation+service");
    model.rows = {app, lib};
    select_all(model);
    model.begin_preview();
    const auto edit = [&] { return model.confirm_edit(nullptr, model.rows.front(), {{"profile", true}}, false); };
    expect(edit() && model.changes().contains(L"member") && model.changes().contains(L"service"),
           "Preview must include group members and dependencies");
    model.discard();
    expect(model.feature_overrides.empty() && !model.base.features.at("mod_observation").requested,
           "Cancel must discard all proposals including implicit dependencies");
    model.read_feature_preferences();
    expect(model.feature_overrides.empty(), "Cancelled changes were saved");
    expect(edit() && model.ready() && model.base.features.at("mod_observation").effective &&
           model.rows[1].features.at("service").effective &&
           model.rows[0].features.at("member").bundled &&
           model.plan.order == rf::managed::Strings{"library_plugin", "client_plugin"},
           "Nested group must enable transitive prerequisites and order its provider first");
    auto copy=app;
    copy.source="workshop:123";
    copy.package.fixes["member"]=true;
    model.rows.push_back(copy);
    model.validate();
    expect(model.confirm_edit(nullptr,model.rows.back(),{{"member",false}},false) &&
           model.rows[0].features.at("profile").requested && model.rows[0].features.at("member").effective &&
           !model.rows.back().features.at("member").requested, "Inactive source affected the running selection");
    expect(model.confirm_edit(nullptr, model.rows[1], {{"alternative", true}}, false) &&
           model.confirm_edit(nullptr, model.rows[1], {{"service", false}}, false) &&
           model.ready() && !model.rows[0].features.at("profile").requested &&
           !model.rows[0].features.at("member").effective &&
           model.rows[1].features.at("alternative").effective,
           "Removing a provider must disable dependent groups but retain satisfied alternatives");
    expect(model.apply(nullptr),"Apply failed");
    Model restored{root, {}, {}, root, cfg, log, true, false};
    restored.profile = model.profile;
    restored.read_feature_preferences();
    expect(restored.feature_overrides == model.feature_overrides, "Confirmed edits did not persist");
    auto first=row("base.demo","local","client");
    auto second=row("b","local","provider");
    auto third=row("c","local","free");
    add(first,"client_switch","|b.service+c.other");
    add(second,"service","|base.demo.client_switch");
    add(third,"other","");
    first.package.fixes["client_switch"]=second.package.fixes["service"]=third.package.fixes["other"]=true;
    Model branches{root, {}, {}, root, cfg, log, true, false};
    branches.rows={first,second,third};
    select_all(branches);
    expect(branches.ready() && branches.plan.order==rf::managed::Strings{"free","client","provider"} &&
        branches.plan.dependencies.at("client").contains("free"), "Alternative with non-cyclic provider rejected");
    auto staged=std::make_unique<rf::WorkshopPlan>();
    branches.plan.put(*staged);
    for (const auto& id:branches.plan.order) {
        auto& plugin=staged->plugins[staged->plugin_count++];
        std::ranges::copy(id,plugin.id);
    }
    auto actual=cfg;
    rf::apply_managed_plan(actual,staged.get());
    expect(!actual.plugins.contains("client_switch") && actual.planned_dependencies==branches.plan.dependencies,
        "Dotted package incorrectly treated as base or dependencies lost");
    staged->plugin_count--;
    bool rejected=false;
    try { auto invalid=cfg; rf::apply_managed_plan(invalid,staged.get()); }
    catch (const std::runtime_error&) { rejected=true; }
    expect(rejected, "Host accepted a different plugin roster");
    branches.rows[2].package.fixes["other"]=false;
    branches.validate();
    expect(!branches.ready(),"Unsatisfied dependency cycle accepted");
    rf::managed::Dictionary numbers{{"demo.one","1"},{"demo.zero","0"}};
    expect(rf::managed::satisfied({},numbers,"demo.one@01") &&
           rf::managed::satisfied({},numbers,"demo.zero@-0") &&
           !rf::managed::satisfied({},numbers,"demo.one@2:3"), "Typed predicates must use numeric comparisons");

    Model transaction{root, {}, {}, root, cfg, log, true, false};
    transaction.profile=root/"combined.ini";
    auto dependent=row("example.dependent","local","dependent");
    auto provider=row("example.support","local","support");
    dependent.package.requires_ids.push_back(provider.package.id);
    add(dependent,"extra","|example.support.service");
    add(provider,"service","|base.mod_observation");
    dependent.package.fixes["extra"]=true;
    transaction.rows={dependent,provider};
    transaction.validate();
    transaction.begin_preview();
    transaction.toggle(0,nullptr);
    expect(transaction.changes().contains(L"example.support") &&
           transaction.changes().contains(L"example.dependent") &&
           transaction.changes().contains(L"service"),"Dependency proposal was incomplete");
    transaction.discard();
    expect(transaction.choices.empty() && transaction.feature_overrides.empty(),"Discarded proposals persisted");
    select_all(transaction);
    transaction.rows[1].package.digest.assign(64,'b');
    transaction.validate();
    rf::manager::accept_changes=true;
    expect(transaction.confirm_edit(nullptr,transaction.rows[0],{{"extra",false}},false) &&
           !transaction.changes().contains(L"SHA-256") && !transaction.ready(),
           "An unrelated edit must preserve the pending approval");
    transaction.toggle(1,nullptr,true);
    expect(transaction.choices.empty(),"Removing a package must remove mandatory dependents together");
    rf::manager::accept_changes = false;
}

void test_group_edits(const fs::path& root,rf::Log& log) {
    rf::Config cfg;
    cfg.fixes["multiplayer_fingerprint"]=true;
    Model m{root,{}, {},root,cfg,log,true,false};
    m.profile=root/"group-edits.ini";
    auto app=row("group.app","local","app");
    const auto add=[&](std::string id,std::string links) {
        app.package.fixes.emplace(id,false);
        app.package.rules.emplace(id,rf::workshop::parse_rule("AI||"+id+"||"+links));
    };
    add("preset","local||nested;mix;extra;support;client;private");
    add("nested","required||mix");
    add("mix","required");
    add("extra","required");
    add("support","required");
    add("client","required|support");
    add("private","local");
    m.rows={app};
    m.validate();
    auto& r=m.rows.front();
    expect(m.group_edit(nullptr,r,"preset",true) && m.group_counts(r,"preset").first==6 &&
        r.features.at("mix").parents.size()==2,"Inactive nested preview failed");
    expect(m.confirm_edit(nullptr,r,{{"mix",false}},false) && m.group_counts(r,"preset").first==4 &&
        !r.features.at("nested").requested && r.features.at("private").requested,"Inactive split lost siblings");
    m.discard();
    select_all(m);
    m.begin_preview();
    expect(m.group_edit(nullptr,r,"preset",true) && m.ready() && m.group_counts(r,"preset").first==6,
        "Nested group count includes a duplicate");
    auto guest=m;
    expect(m.confirm_edit(nullptr,r,{{"extra",false}},false) && m.ready() && !r.features.at("preset").requested &&
        m.group_counts(r,"preset").first==5 && r.features.at("nested").effective,"Group split lost unrelated effects");
    guest.receive(m.share(false),false);
    expect(guest.ready() && !guest.rows.front().features.at("preset").requested &&
        guest.rows.front().features.at("private").effective && guest.share(false)==m.share(false),
        "Local group overrode mandatory transfer or lost local sibling");
    m.undo();
    expect(r.features.at("preset").effective && m.group_counts(r,"preset").first==6,"Undo did not restore group");
    expect(m.confirm_edit(nullptr,r,{{"mix",false},{"support",false}},false,true) && m.ready() &&
        !r.features.at("nested").effective && !r.features.at("client").effective &&
        r.features.at("private").effective && r.features.at("extra").effective,"Bulk split ignored explicit dependencies");
    expect(m.group_edit(nullptr,r,"preset",true) && m.group_counts(r,"preset").first==6 &&
        m.group_edit(nullptr,r,"preset",false) && m.group_counts(r,"preset").first==0,"Group off left direct requests active");
}

void test_variants(const fs::path& root, rf::Log& log) {
    rf::Config cfg;
    cfg.fixes["multiplayer_fingerprint"]=true;
    Model m{root, {}, {}, root, cfg, log, true, false};
    m.profile=root/"variants.ini";
    auto a=row("worlds","local","worlds_module");
    auto b=row("fixes","local","fixes_module");
    a.package.fixes={{"budget",false},{"quota",false},{"zoom",false},{"stock",false},{"small",false},{"big",false}};
    a.package.claims={{"budget",{"path_search_work","fixed"}},{"quota",{"path_search_work","limited"}},
        {"zoom",{"camera_zoom","two"}},{"stock",{"great_lakes_data","stock"}},
        {"small",{"great_lakes_data","z38"}},{"big",{"great_lakes_data","z38"}}};
    a.package.fixes.emplace("old_option",false);
    a.package.fixes.emplace("new_option",false);
    a.package.rules["old_option"].conflicts={"new_option"};
    b.package.fixes={{"extra_zoom",false}};
    b.package.claims={{"extra_zoom",{"camera_zoom","three"}}};
    m.rows={a,b};
    m.validate();
    expect(!m.rows[0].features.at("quota").alternatives.empty(),"Inactive alternatives missing");
    const auto inactive=m.rows[0].features.at("quota").alternatives.begin()->first;
    expect(m.alternatives.at(inactive).members.size()==2 && !m.alternatives.at(inactive).pending,
        "An inactive package must expose its choices before activation");
    select_all(m);
    m.begin_preview();
    expect(m.select_variant(nullptr,m.rows[0],"choice_new_option_old_option","old_option") &&
        m.rows[0].features.at("old_option").effective,"Pair exclusion missing before activation");
    m.undo();
    expect(!m.rows[0].features.at("old_option").effective,"Variant undo lost");
    const rf::manager::FeatureOverrides both{{"budget",true},{"quota",true}};
    expect(m.confirm_edit(nullptr,m.rows[0],both,false,true) && !m.ready() &&
        m.alternatives.at("path_search_work").pending,"A new bulk choice must remain unresolved");
    expect(m.rows[0].problem==L"Pathfinding — Choose one option.","Duplicate pathfinding instructions");
    expect(m.select_variant(nullptr,m.base,"path_search_work","limited") && m.ready() &&
        m.rows[0].features.at("quota").effective && !m.rows[0].features.at("budget").requested,
        "Choosing a variant must resolve conflicts without changing the displayed mod");
    m.confirm_edit(nullptr,m.rows[0],both,false,true);
    expect(m.ready() && m.alternatives.at("path_search_work").selected=="limited","Bulk reset the variant");
    expect(m.select_variant(nullptr,m.rows[0],"path_search_work",""),"Original was ignored");
    m.confirm_edit(nullptr,m.rows[0],both,false,true);
    expect(m.ready() && !m.rows[0].features.at("quota").requested &&
        !m.rows[0].features.at("budget").requested,"Bulk did not preserve explicit original");
    m.save_feature_preferences();
    Model reopened{root, {}, {}, root, cfg, log, true, false};
    reopened.profile=m.profile;
    reopened.rows={a,b};
    reopened.read_feature_preferences();
    select_all(reopened);
    reopened.confirm_edit(nullptr,reopened.rows[0],both,false,true);
    expect(reopened.ready() && reopened.alternatives.at("path_search_work").selected.empty(),
        "Explicit original was not preserved when reopening");
    expect(m.select_variant(nullptr,m.rows[0],"camera_zoom","three") &&
        m.rows[1].features.at("extra_zoom").effective,"Cross-package provider not enabled");
    expect(m.select_variant(nullptr,m.rows[1],"camera_zoom","two") &&
        !m.rows[1].features.at("extra_zoom").requested && m.rows[0].features.at("zoom").effective,
        "Cross-package alternative left its competitor active");
    auto shared=m;
    shared.confirm_edit(nullptr,shared.rows[0],{{"stock",true}},false);
    shared.confirm_edit(nullptr,shared.rows[0],{{"small",true},{"stock",true}},false,true);
    expect(shared.ready() && shared.alternatives.at("great_lakes_data").selected=="stock" &&
        shared.rows[0].features.at("small").requested && !shared.rows[0].features.at("small").effective,
        "Bulk forgot the already selected shared variant");
    shared.select_variant(nullptr,shared.rows[0],"great_lakes_data","z38");
    shared.confirm_edit(nullptr,shared.rows[0],{{"big",true}},false,true);
    expect(shared.ready() && shared.alternatives.at("great_lakes_data").selected=="z38" &&
        shared.rows[0].features.at("small").effective && shared.rows[0].features.at("big").effective,
        "A new shared provider lost the prior choice");
    m.confirm_edit(nullptr,m.rows[0],{{"small",true},{"stock",true}},false,true);
    expect(m.alternatives.at("great_lakes_data").shared && m.alternatives.at("great_lakes_data").pending &&
        m.select_variant(nullptr,m.rows[0],"great_lakes_data","z38") && m.ready() &&
        m.rows[0].features.at("small").effective && !m.rows[0].features.at("big").requested,
        "A shared variant must preserve individual switches");
    for(bool full:{false,true}) {
        auto guest=m;
        guest.select_variant(nullptr,guest.rows[1],"path_search_work","fixed");
        guest.receive(m.share(full),full);
        expect(guest.ready() && guest.share(full)==m.share(full),"Variant transfer inconsistent");
    }
}

void test_modes(const fs::path& root, rf::Log& log) {
    rf::Config cfg;
    auto cbp = row("cbp", "local", "cbp_plugin");
    auto mixed = row("worlds", "local", "mixed_plugin");
    auto equal = row("compatible", "local", "equal_plugin");
    auto third = row("third", "local", "third_plugin");
    cbp.package.fixes = {{"cbp_rng", true}, {"cbp_other", true}};
    mixed.package.fixes = {{"mixed_rng", true}, {"whole_world", true}};
    equal.package.fixes = {{"equal_rng", true}};
    third.package.fixes = {{"third_rng", true}};
    cbp.package.claims = {{"cbp_rng", {"rng", "cbp"}}};
    mixed.package.claims = {{"mixed_rng", {"rng", "mixed"}}};
    equal.package.claims = {{"equal_rng", {"rng", "cbp"}}};
    third.package.claims = {{"third_rng", {"rng", "third"}}};
    mixed.package.prerequisites = {{"whole_world", {"rng", "mixed"}}};

    Model model{root, {}, {}, root, cfg, log, true, false};
    model.profile = root / "modes.ini";
    model.quick = true;
    model.rows = {cbp, mixed, equal, third};
    select_all(model);
    expect(!model.ready() && model.modes.at("rng").providers.size() == 3 &&
        model.rows[0].problem.contains(L"Choose") && model.rows[1].problem.contains(L"Choose"),
        "An unresolved conflict with a third mode must block play, even for quick start");

    model.choose_mode("rng", "cbp");
    expect(model.ready() && model.modes.at("rng").selected == "cbp" &&
        model.rows[0].features.at("cbp_rng").effective && model.rows[2].features.at("equal_rng").effective &&
        model.rows[1].features.at("whole_world").reason.contains(L"Requires") &&
        !model.rows[1].features.at("whole_world").effective && model.rows[1].features.at("whole_world").requested &&
        model.launch_overrides(model.rows[1]).at("mixed_rng") == false &&
        model.launch_overrides(model.rows[1]).at("whole_world") == false &&
        model.rows[0].features.at("cbp_other").effective,
        "CBP mode must share equal providers and suspend only incompatible features and prerequisites");

    Model loaded{root, {}, {}, root, cfg, log, true, false};
    loaded.profile = model.profile;
    loaded.rows = model.rows;
    loaded.read_feature_preferences();
    select_all(loaded);
    expect(loaded.ready() && loaded.modes.at("rng").selected == "cbp", "Mode must persist");
    loaded.rows[0].package.version="2.0.0";
    loaded.validate();
    expect(!loaded.ready() && loaded.modes.at("rng").selected.empty(),"New provider version inherited an old choice");
    loaded.rows[0].package.version=cbp.package.version;
    loaded.validate();
    expect(loaded.ready() && loaded.modes.at("rng").selected=="cbp","Returning to a known combination lost its choice");
    loaded.choose_mode("rng", "mixed");
    expect(loaded.ready() && loaded.rows[1].features.at("mixed_rng").effective &&
        loaded.rows[1].features.at("whole_world").effective && !loaded.rows[0].features.at("cbp_rng").effective,
        "Switching back to Mixed must restore dependent settings automatically");

    loaded.edit_features(loaded.rows[0], {{"cbp_rng", false}}, false);
    loaded.choices.erase("compatible");
    loaded.choices.erase("third");
    cfg.fixes["mixed_rng"] = false;
    loaded.validate();
    expect(loaded.ready() && loaded.modes.empty() && !loaded.rows[1].features.at("whole_world").effective,
        "Both disabled providers must leave the mode unselected and suspend the dependent feature");
    loaded.edit_features(loaded.rows[1], {{"mixed_rng", true}}, false);
    expect(loaded.launch_overrides(loaded.rows[1]).at("mixed_rng") &&
        loaded.rows[1].features.at("whole_world").effective,
        "A launcher override must take precedence over a false profile value");
    loaded.edit_features(loaded.rows[1], {}, true);
    expect(!loaded.rows[1].features.at("mixed_rng").requested && loaded.launch_overrides(loaded.rows[1]).at("whole_world") == false,
        "Reset must restore inheritance and keep prerequisite checks");
    Model other{root, {}, {}, root, cfg, log, true, false};
    other.profile = root / "other.ini";
    other.read_feature_preferences();
    expect(other.mode_choices.empty() && other.feature_overrides.empty(), "Launcher preferences crossed profile boundaries");
    loaded.rows[0].package.fixes.erase("cbp_rng");
    loaded.rows[0].package.claims.erase("cbp_rng");
    loaded.rows[0].package.digest.assign(64, 'b');
    loaded.validate();
    expect(!loaded.ready() && !loaded.launch_overrides(loaded.rows[0]).contains("cbp_rng"),
           "Removed option must be ignored and updated package must require approval");
}

void verify_cbp_plan(const Model& model, std::string_view option, bool enabled) {
    rf::WorkshopSession session;
    model.stage(session);
    const auto* plan = static_cast<const rf::WorkshopPlan*>(
        MapViewOfFile(session.mapping(), FILE_MAP_READ, 0, 0, sizeof(rf::WorkshopPlan)));
    expect(plan != nullptr, "Could not read the CBP start plan");
    const auto count = plan->option_count;
    const auto requested = std::ranges::find_if(std::span(plan->options).first(count), [option](const auto& entry) {
        return entry.id == option;
    });
    const auto correct_switch = requested != std::span(plan->options).first(count).end() && requested->mode ==
        (enabled ? rf::WorkshopOptionMode::launcher_enabled : rf::WorkshopOptionMode::launcher_disabled);
    const auto unchanged = std::ranges::count_if(std::span(plan->options).first(count),
        [](const auto& value) { return value.mode == rf::WorkshopOptionMode::package_enabled; });
    UnmapViewOfFile(plan);
    expect(count == 23 && correct_switch && unchanged == 22,
        "One CBP setting must change only its own start-plan value");
}

void test_cbp_package(const fs::path& root, const fs::path& package_path, rf::Log& log) {
    const auto inspected = rf::workshop::inspect_local(package_path);
    expect(inspected && inspected->id == "roncbpexe" && inspected->fixes.size() == 23 &&
        inspected->claims.contains("roncbpexe_random_mapping"), "Missing managed CBP package features");
    const auto& package = *inspected;
    const auto module = LoadLibraryW((package_path / L"plugins" / L"roncbpexe.dll").c_str());
    expect(module != nullptr, "Could not load CBP descriptor into the standalone test");
    const auto get = std::bit_cast<RoNFixesGetPluginV1Fn>(GetProcAddress(module, "RoNFixesGetPluginV1"));
    const auto* descriptor = get ? get() : nullptr;
    std::set<std::string> descriptor_ids;
    if (descriptor && descriptor->features)
        for (auto names = descriptor->features; *names; ++names) descriptor_ids.emplace(*names);
    FreeLibrary(module);
    expect(descriptor_ids.size() == package.fixes.size() &&
        std::ranges::all_of(package.fixes, [&](const auto& entry) {
            return entry.second && descriptor_ids.contains(entry.first);
        }), "Manifest and CBP DLL feature lists must agree");

    rf::Config cfg;
    Model model{root, {}, {}, root, cfg, log, true, false};
    model.profile = root / "cbp-test.ini";
    model.rows.push_back({package, "local", L"RONCBPExe", {}, {}, false, false, true});
    rf::workshop::approve(package, root);
    select_all(model);
    expect(model.ready() && model.rows.front().features.size() == 23, "CBP options were not exposed to the editor");
    for (const auto& [id, default_value] : package.fixes) {
        model.edit_features(model.rows.front(), {{id, false}}, true);
        verify_cbp_plan(model, id, false);
        model.edit_features(model.rows.front(), {{id, true}}, false);
        verify_cbp_plan(model, id, true);
    }
    model.edit_features(model.rows.front(), {}, true);
    expect(model.launch_overrides(model.rows.front()).empty(), "Restoring CBP defaults retained an override");
}

void test_managed_pair(const fs::path& root, const fs::path& cbp_path, const fs::path& worlds_path, rf::Log& log) {
    const auto cbp = rf::workshop::inspect_local(cbp_path);
    const auto worlds = rf::workshop::inspect_local(worlds_path);
    expect(cbp && worlds && worlds->id == "ron_new_worlds", "Expected both managed release packages");
    const auto assert_suspended = [](const Model& model, std::string_view id) {
        const auto row = std::ranges::find_if(model.rows, [id](const Row& row) { return row.features.contains(id); });
        expect(row != model.rows.end(), "Expected a released option");
        const auto& preview = row->features.find(id)->second;
        expect(preview.requested && !preview.effective && !preview.reason.empty(),
               "A staged option must retain the user's request and explain its suspension");
    };

    rf::Config cfg;
    cfg.fixes["new_worlds_integer_random_mapping"] = true;
    cfg.fixes["new_worlds_whole_world"] = true;
    std::vector<std::string> mixed_map_sizes;
    for (const auto* id : {"new_worlds_great_lakes_z38_medium", "new_worlds_great_lakes_z38_wide_maps",
                           "new_worlds_whole_world_z38_sizes", "new_worlds_ordinary_z38_sizes",
                           "new_worlds_random_z38_sizes"}) {
        if (!worlds->fixes.contains(id)) continue;
        mixed_map_sizes.emplace_back(id);
        cfg.fixes[id] = true;
    }
    Model model{root, {}, {}, root, cfg, log, true, false};
    // Supply the independent map prerequisites so only the RNG choice is under test.
    for (const auto* id : {"mod_observation", "new_worlds_river_search_budget", "new_worlds_world_coordinate_capacity",
                           "new_worlds_terrain_picking", "new_worlds_wide_mountain_point_indices",
                           "new_worlds_wide_region_candidates", "new_worlds_weighted_region_choice",
                           "new_worlds_large_world_resource_assignment", "new_worlds_wide_border_morph",
                           "new_worlds_terrain_transition_budget", "new_worlds_whole_world_assets"})
        if (cfg.fixes.contains(id) || worlds->fixes.contains(id)) cfg.fixes[id] = true;
    model.profile = root / "release-pair.ini";
    model.rows = {{*cbp, "local", L"RONCBPExe", {}, {}, false, false, true},
                  {*worlds, "local", L"RoNNewWorlds", {}, {}, false, false, true}};
    rf::workshop::approve(*worlds, root);
    select_all(model);
    expect(!model.ready(), "Both released RNG requests must be visible as a conflict");

    const auto verify_launch = [&](bool cbp_selected) {
        rf::WorkshopSession session;
        model.stage(session);
        const auto* plan = static_cast<const rf::WorkshopPlan*>(
            MapViewOfFile(session.mapping(), FILE_MAP_READ, 0, 0, sizeof(rf::WorkshopPlan)));
        expect(plan != nullptr, "Could not read the managed pair start plan");
        std::map<std::string, rf::WorkshopOptionMode, std::less<>> options;
        const auto plugin_count = plan->plugin_count;
        for (const auto& option : std::span(plan->options).first(plan->option_count))
            options.emplace(option.id, option.mode);
        fs::path worlds_directory;
        for (const auto& plugin : std::span(plan->plugins).first(plugin_count))
            if (std::string_view(plugin.id) == "ron_new_worlds") worlds_directory = plugin.directory;
        UnmapViewOfFile(plan);
        const auto assets = worlds_path / L"plugin-assets/ron_new_worlds";
        if (fs::exists(assets)) {
            expect(!worlds_directory.empty(), "The plan did not identify the staged New Worlds plugin");
            for (const auto* path : {L"mapstyles/ronnewworlds-greatlakes-14.xml", L"mapstyles/ronnewworlds-default.xml",
                                     L"Data/ronnewworlds-tilesets.xml"}) {
                expect(rf::file_sha256(worlds_directory / L"ron_new_worlds" / path) == rf::file_sha256(assets / path),
                       "The launcher plan must use the approved New Worlds XMLs next to the staged DLL");
            }
        }
        using enum rf::WorkshopOptionMode;
        expect(plugin_count == 2 && options.size() == cbp->fixes.size() + worlds->fixes.size() &&
            options.at("roncbpexe_random_mapping") == (cbp_selected ? package_enabled : launcher_disabled) &&
            options.at("new_worlds_integer_random_mapping") == (cbp_selected ? launcher_disabled : package_disabled) &&
            options.at("new_worlds_whole_world") == (cbp_selected ? launcher_disabled : package_disabled),
            "The launch plan must suppress the losing modes and retain inherited profile values");
        for (const auto& id : mixed_map_sizes)
            expect(options.at(id) == (cbp_selected ? launcher_disabled : package_disabled),
                   "Only Mixed should retain the configured larger size profiles");
    };

    model.choose_mode("integer_random_mapping", "cbp_alpha11");
    assert_suspended(model, "new_worlds_integer_random_mapping");
    assert_suspended(model, "new_worlds_whole_world");
    for (const auto& id : mixed_map_sizes) assert_suspended(model, id);
    verify_launch(true);
    model.choose_mode("integer_random_mapping", "mixed_multiply_high");
    assert_suspended(model, "roncbpexe_random_mapping");
    expect(model.rows[1].features.at("new_worlds_whole_world").effective,
           "Selecting Mixed must restore Whole World without editing its request");
    for (const auto& id : mixed_map_sizes)
        expect(model.rows[1].features.at(id).effective, "Selecting Mixed must restore the requested larger profiles");
    verify_launch(false);
}

void test_release_packages(const fs::path& root, const fs::path& cbp, const fs::path& worlds,
                           const fs::path& fixes, rf::Log& log) {
    rf::Config cfg;
    cfg.fixes["multiplayer_fingerprint"] = true;
    Model model{root, {}, {}, root, cfg, log, true, false};
    model.profile = root / "releases.ini";
    for (const auto& path : {cbp, worlds, fixes}) {
        const auto pkg = rf::workshop::inspect_local(path);
        expect(pkg && !pkg->rules.empty(), "Expected an installed format 4 add-on");
        rf::workshop::approve(*pkg, root);
        model.rows.push_back({*pkg, "local", rf::manager::wide(pkg->name), {}, {}, false, false, true});
    }
    select_all(model);
    for (bool german : {true,false}) {
        auto localized=model;
        localized.german=german;
        localized.validate();
        const auto check_help=[&](const Row& owner) {
            for (const auto& [id,feature]:owner.features) {
                const auto& rule=owner.package.rules.at(id);
                const auto& help=german && !rule.help_de.empty() ? rule.help_de : rule.help;
                expect(feature.description==rf::manager::wide(help),"Wrong localized feature explanation");
            }
        };
        check_help(localized.base);
        for (const auto& owner:localized.rows) check_help(owner);
        for (const auto& setting:localized.rows[1].values)
            expect(!setting.help.empty(),"Numeric setting lost its explanation");
    }
    {
        auto air=model;
        const std::string group="new_worlds_ai_air_raids_profile";
        expect(air.group_edit(nullptr,air.rows[1],group,true) && air.group_counts(air.rows[1],group).first==13,
            "Expected all 13 unique air raid members");
        auto fresh=model;
        fresh.feature_overrides[{"base","local"}]["mod_observation"]=false;
        fresh.validate();
        fresh.begin_preview();
        expect(!fresh.base.features.at("mod_observation").requested,"Need clean local diagnostics");
        fresh.receive(air.share(false),false);
        expect(fresh.ready() && fresh.base.features.at("mod_observation").effective &&
               fresh.group_counts(fresh.rows[1],group).first==13 &&
               fresh.changes().contains(fresh.base.features.at("mod_observation").name),
               "Fresh mandatory import must show and enable the required local prerequisite");
        auto partial=air;
        expect(partial.confirm_edit(nullptr,partial.rows[1],{{"new_worlds_ai_bomber_recall",false}},false)
            && partial.group_counts(partial.rows[1],group).first==12,"Expected twelve remaining air raid settings");
        for (bool full:{false,true}) {
            auto guest=air;
            guest.receive(partial.share(full),full);
            expect(guest.ready() && guest.group_counts(guest.rows[1],group).first==12 &&
                !guest.rows[1].features.at(group).requested,"Local air raid group overrode host's partial choice");
            guest.receive(air.share(full),full);
            expect(guest.ready() && guest.group_counts(guest.rows[1],group).first==13 &&
                guest.share(full)==air.share(full),"Unable to restore all air raid settings");
        }
    }
    auto search=model;
    search.profile=root/"search.ini";
    rf::manager::accept_changes=true;
    expect(search.confirm_edit(nullptr,search.rows[1],{{"new_worlds_path_search_budget",true},
        {"new_worlds_path_search_quota",true},{"new_worlds_route_search_diagnostics_log",true}},false)
        && !search.ready(), "Two path search policies need an explicit choice");
    for (const auto fixed:{true,false}) {
        search.choose_mode("path_search_work",fixed?"fixed_250":"quota_250_4");
        const auto& options=search.rows[1].features;
        expect(search.ready() && options.at("new_worlds_path_search_budget").effective==fixed &&
            options.at("new_worlds_path_search_quota").effective!=fixed &&
            options.at("new_worlds_route_search_diagnostics_log").effective,
            "Path search choice must preserve the applicable diagnostics");
    }
    for(bool full:{false,true}) {
        auto guest=model;
        const auto packet=search.share(full);
        guest.receive(packet,full);
        expect(guest.share(full)==packet && guest.ready(),"Release profile failed exchange");
        expect(search.share(true).size()+search.share(false).size()<=2000,"Lobby profile exceeds budget");
    }
    {
        auto host=model;
        host.begin_preview();
        auto guest=host;
        const auto key=std::pair(std::string("ron_new_worlds"),std::string("ron-new-worlds.startup"));
        guest.values.at(key).at("army_scale")="123";
        guest.validate();
        if (!host.rows[1].features.at("new_worlds_ai_land_army_growth").effective) {
            guest.receive(host.share(false),false);
            expect(guest.values.at(key).at("army_scale")=="123","Inactive preference leaked into mandatory transfer");
        }
        guest.receive(host.share(true),true);
        expect(guest.values.at(key)==host.values.at(key),"Full profile missed startup settings");
    }
    auto typed=model;
    typed.profile=root/"predicate.ini";
    typed.rows[0].package.rules.at("roncbpexe_random_mapping").needs.push_back(
        "ron_new_worlds.ron_new_worlds/units_per_player@15000");
    typed.validate();
    expect(typed.ready(),"Exact setting requirement rejected default");
    rf::manager::accept_changes=true;
    typed.toggle(1,nullptr,true);
    expect(typed.ready() && !typed.rows[0].features.at("roncbpexe_random_mapping").requested &&
           typed.changes().contains(L"CBP"), "Removing a value provider must include the dependent setting");
    const auto& nw = model.rows[1];
    const auto& rfmod = model.rows[2];
    expect(model.ready() && model.plan.entries.size() == 256 && model.plan.presets.size() == 5 &&
           nw.values.size() == 5 && rfmod.features.size() == 74 &&
           rfmod.features.at("multiplayer_create_pre_submit").bundled &&
           !rfmod.features.at("graphics_device_diagnostics").requested &&
           !model.plan.entries.contains("serp.ronfixes.multiplayer_fixes"),
           "Release defaults must include every switch and typed value, excluding DLL containers");
    rf::manager::accept_changes = true;
    expect(model.confirm_edit(nullptr, nw, {{"new_worlds_ai_air_raids_profile", true},
           {"new_worlds_whole_world", true}, {"new_worlds_camera_zoom", true}}, false),
           "Cannot request the New Worlds feature group");
    expect(!model.ready() && model.modes.at("camera_zoom").providers.size() == 2 &&
           model.modes.at("integer_random_mapping").providers.size() == 2,
           "Both release conflicts must require explicit decisions");
    model.choose_mode("integer_random_mapping", "cbp_alpha11");
    expect(!model.ready(), "One mode choice must not resolve another conflict");
    const auto verify = [&](bool worlds_wins) {
        expect(model.ready(), "Resolved release selection cannot start");
        rf::WorkshopSession session;
        model.stage(session);
        rf::Config actual = cfg;
        auto& plan = session.plan();
        rf::apply_managed_plan(actual, &plan);
        const auto plugins = std::span(plan.plugins).first(plan.plugin_count);
        const auto loaded = [&](std::string_view id) {
            return std::ranges::any_of(plugins, [id](const auto& p) { return id == p.id; });
        };
        expect(loaded("farther_zoom") != worlds_wins && !loaded("graphics_device_diagnostics") &&
               loaded("multiplayer_fixes") && loaded("roncbpexe") && loaded("ron_new_worlds") &&
               plan.option_count == 239 && actual.planned_labels.size() == 256 &&
               actual.enabled("new_worlds_camera_zoom") == worlds_wins &&
               actual.enabled("new_worlds_whole_world") == worlds_wins &&
               actual.enabled("roncbpexe_random_mapping") != worlds_wins &&
               actual.enabled("new_worlds_ai_land_army_growth") &&
               actual.planned_bundled.contains("new_worlds_ai_land_army_mix") &&
               actual.planned_settings.at("ron_new_worlds/army_scale") == "100" &&
               actual.enabled("mod_observation") &&
               actual.planned_required.contains("multiplayer_text_transport") &&
               !actual.planned_required.contains("farther_zoom"),
               "Applied host plan differs from the selected release modes or grouping");
    };
    model.choose_mode("camera_zoom", "level_3");
    verify(false);
    model.choose_mode("integer_random_mapping", "mixed_multiply_high");
    model.choose_mode("camera_zoom", "level_2");
    verify(true);
    rf::manager::accept_changes = false;
}

void test_launcher_language_and_paths(const fs::path& root, rf::Config& config, rf::Log& log) {
    const auto installation = root / "install";
    const auto other = root / "other";
    fs::create_directory(installation);
    fs::create_directory(other);
    const auto state = rf::manager::install_state(installation);
    expect(state.filename().native().size() == 20 && state == rf::manager::install_state(installation / "."),
        "The installation key must be compact and stable");
    expect(state != rf::manager::install_state(other), "Different installs must not share settings");
    const auto test_state = root / state.filename();
    Model model{installation, {}, {}, test_state, config, log, true, false};
    model.save_feature_preferences();
    expect(fs::exists(test_state / L"Features.ini"), "Default profile must use the short filename");
    model.profile = installation / L"ronmodbase.INI";
    model.save_feature_preferences();
    model.profile = other / L"RONModBase.ini";
    model.save_feature_preferences();
    unsigned count = 0;
    for (const auto& file : fs::directory_iterator(test_state)) {
        ++count;
        expect(file.path().filename().native().size() <= 33, "Unexpected long feature filename");
    }
    expect(count == 2, "Profile keys should distinguish directories and ignore case");

    // This test runs in its own process. Restore automatic selection after the overrides.
    SetEnvironmentVariableW(L"RONMODBASE_LANG", L"EN");
    expect(!rf::launcher_german(), "English override ignored");
    SetEnvironmentVariableW(L"RONMODBASE_LANG", L"de");
    expect(rf::launcher_german(), "German override ignored");
    SetEnvironmentVariableW(L"RONMODBASE_LANG", L"de-invalid");
    expect(rf::launcher_german() == (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_GERMAN),
        "An invalid language must preserve automatic selection");
    SetEnvironmentVariableW(L"RONMODBASE_LANG", nullptr);
}

void test_bhs_order(const fs::path& directory, const rf::Config& config, rf::Log& log) {
    const auto root=directory/"bhs-order";
    fs::create_directories(root);
    Model model{root, {}, {}, root, config, log, true, false};
    model.profile=root/"RONModBase.ini";
    model.validate();
    model.begin_preview();
    const rf::automatic_scripts::Entry before{rf::utf8((root/L"First script.BHS").wstring()),true,true};
    const rf::automatic_scripts::Entry after{rf::utf8((root/L"Last script.bhs").wstring()),true,false};
    const rf::automatic_scripts::Entry disabled{rf::utf8((root/L"Disabled script.bhs").wstring()),false,false};
    model.bhs_order={before,{},disabled,after};
    expect(model.dirty() && model.save_as(nullptr,L"BHS order"),"BHS order did not participate in Save as");
    model.load_profile(L"Standard");
    expect(model.bhs_order==rf::automatic_scripts::Order{{}},"Legacy profile did not get one game-script entry");
    model.load_profile(L"BHS order");
    expect(model.bhs_order==rf::automatic_scripts::Order{before,{},disabled,after},"Profile lost BHS order or flags");
    Model reopened{root, {}, {}, root, config, log, true, false};
    reopened.profile=model.profile;
    reopened.read();
    reopened.read_feature_preferences();
    expect(reopened.bhs_order==model.bhs_order,"Launcher restart lost the BHS order");
    rf::WorkshopSession launch;
    model.stage(launch);
    auto applied=config;
    rf::apply_managed_plan(applied,&launch.plan());
    expect(applied.bhs_order==rf::automatic_scripts::Order{before,{},after},"Launch plan lost order or included a disabled script");
}

void test_profiles(const fs::path& directory, rf::Config& config, rf::Log& log) {
    const auto root=directory/"preview";
    fs::create_directories(root);
    Model m{root, {}, {}, root, config, log, true, false};
    m.profile=root/"RONModBase.ini";
    auto sample=row("sample","local","example");
    sample.package.fixes["sample_switch"]=false;
    sample.approved=false;
    const auto file=root/"example.settings.xml";
    std::ofstream(file)<<"<SETTINGS id=\"fixture.startup\" format=\"1\" plugin=\"example\">"
        "<OPTION id=\"startup_value\" type=\"integer\" name=\"Threshold\" default=\"10\" "
        "scope=\"startup\" min=\"1\" max=\"60\" step=\"1\"/>"
        "</SETTINGS>";
    sample.package.native_settings.emplace("example",file);
    const auto option=std::pair(std::string("example"),std::string("fixture.startup"));
    const auto preset=root/"settings"/"presets"/"native"/"example"/"package-fixture.startup.ini";
    const auto change_value=[&](std::string value) {
        m.edit_values()->at(option).at("startup_value")=std::move(value);
        m.finish_values();
    };
    m.rows={sample};
    m.validate();
    m.begin_preview();
    rf::manager::accept_changes=false;
    m.toggle(0,nullptr);
    expect(!m.dirty() && !m.rows.front().selected,"Declining trust enabled a package");
    rf::manager::accept_changes=true;
    m.toggle(0,nullptr);
    expect(m.dirty() && m.trusted(m.rows.front()) && m.ready(),"Trust must be staged in memory");
    expect(m.confirm_edit(nullptr,m.rows.front(),{{"sample_switch",true}},false) &&
           m.changed(m.rows.front(),"sample_switch"),"Preview did not expose a switch edit");
    m.quick=true;
    m.save();
    Model check{root, {}, {}, root, config, log, true, false};
    check.read();
    expect(check.quick && check.choices.empty() && !fs::exists(root/"Features.ini"),
        "Saving global preferences leaked a draft");
    m.undo();
    expect(!m.rows.front().features.at("sample_switch").requested && m.rows.front().selected,
           "Undo should revert one operation");
    m.discard();
    expect(!m.dirty() && !m.trusted(m.rows.front()) && !m.rows.front().selected,"Discard failed");
    change_value("20");
    expect(!fs::exists(preset),"Editing a startup value wrote to disk");
    m.discard();
    expect(m.values.at(option).at("startup_value")=="10","Discard lost original startup value");
    change_value("30");
    const auto initial=m.large_address_aware;
    m.choose_large_address_aware(!initial);
    expect(m.save_as(nullptr,L"Test / Multiplayer") && !m.dirty() && m.profiles().size()==2,"Save as failed");
    expect(fs::exists(preset),"Applying a profile did not save its startup values");
    m.rename_profile(L"Solo");
    m.load_profile(L"Standard");
    expect(m.values.at(option).at("startup_value")=="10","Standard inherited a later startup value");
    m.undo();
    expect(m.active_profile==L"Solo" && !m.dirty() && m.values.at(option).at("startup_value")=="30",
           "Undo profile switch did not restore values");
    m.load_profile(L"Standard");
    expect(m.active_profile==L"Standard" && m.large_address_aware==initial && m.dirty(),"Profile preview failed");
    check.read();
    expect(check.active_profile==L"Solo","Profile load should not immediately save");
    m.discard();
    expect(m.active_profile==L"Solo" && m.large_address_aware!=initial,"Profile discard failed");
    m.new_profile(L"Fresh");
    expect(m.large_address_aware==initial && m.dirty(),"New profile did not start at defaults");
    m.discard();
    m.delete_profile();
    expect(m.active_profile==L"Standard" && m.profiles().size()==1 && !m.dirty(),"Profile delete failed");
    m.choose_large_address_aware(!initial);
    change_value("40");
    fs::remove(root/"Launcher.ini");
    fs::create_directory(root/"Launcher.ini");
    bool failed=false;
    try { m.apply(nullptr); } catch (const std::exception&) { failed=true; }
    expect(failed && m.dirty(),"Failed apply discarded pending edits");
    check.profile=m.profile;
    check.read_feature_preferences();
    expect(check.large_address_aware==initial,"Failed apply leaked new LAA state");
    const auto disk=rf::mod_settings::load_preset(rf::mod_settings::load_manifest(file),preset.parent_path());
    expect(disk.at("startup_value")=="10","Failed apply leaked new startup value");
    fs::remove(root/"Launcher.ini");
    m.discard();
    for (const auto& invalid : {std::wstring(L"STandARD"),std::wstring(L" leading"),std::wstring(65,L'x')}) {
        bool rejected=false;
        try { m.new_profile(invalid); } catch (const std::runtime_error&) { rejected=true; }
        expect(rejected && !m.dirty(),"Invalid name changed the current profile");
    }
    // Simulate an older, trusted snapshot, then a different installed version of the same mod.
    m.rows.front().approved=true;
    m.toggle(0,nullptr);
    change_value("50");
    expect(m.save_as(nullptr,L"Earlier"),"Failed to create earlier profile");
    m.load_profile(L"Standard");
    expect(m.apply(nullptr),"Failed to restore Standard");
    std::ofstream(file)<<"<SETTINGS id=\"fixture.startup\" format=\"1\" plugin=\"example\">"
        "<OPTION id=\"startup_value\" type=\"integer\" name=\"Threshold\" default=\"8\" "
        "scope=\"startup\" min=\"1\" max=\"15\" step=\"1\"/>"
        "</SETTINGS>";
    m.rows.front().package.digest.assign(64,'b');
    rf::manager::accept_changes=false;
    m.load_profile(L"Earlier");
    expect(m.active_profile==L"Standard" && !m.dirty(),"Different mod version was silently trusted");
    rf::manager::accept_changes=true;
    m.load_profile(L"Earlier");
    expect(m.active_profile==L"Earlier" && m.values.at(option).at("startup_value")=="8",
           "Out-of-range value must use the updated default");
    m.discard();
    std::ofstream(file)<<"<SETTINGS id=\"fixture.startup\" format=\"1\" plugin=\"example\">"
        "<OPTION id=\"replacement\" type=\"integer\" name=\"Threshold\" default=\"7\" "
        "scope=\"startup\" min=\"1\" max=\"15\" step=\"1\"/>"
        "</SETTINGS>";
    m.rows.front().package.digest.assign(64,'a');
    m.load_profile(L"Earlier");
    expect(!m.values.at(option).contains("startup_value") && m.values.at(option).at("replacement")=="7",
           "Removed option must not prevent compatible settings from being saved");
    m.toggle(0,nullptr,true);
    expect(m.apply(nullptr),"Could not save disabled mod after option removal");
    rf::manager::accept_changes=false;
}

void test_virtual_profiles(const fs::path& directory,rf::Log& log) {
    using namespace rf::mod_settings;
    const auto root=directory/"virtual-profiles";
    const auto game=root/"game";
    const auto exe=game/"riseofnations.exe";
    const auto presets=root/"custom presets";
    const auto a=game/"mods"/"First", b=game/"mods"/"Second";
    const auto make=[](const fs::path& package,std::string_view id) {
        fs::create_directories(package/"Data");
        std::ofstream(package/"info.xml")<<"<ROOT><INFO name=\"Pilot\" version=\"1\"/><FILES complete=\"1\"/></ROOT>";
        std::ofstream(package/"Data"/"rules.xml")<<"<ROOT><POP value=\"200\"/></ROOT>";
        std::ofstream(package/manifest_filename)<<"<SETTINGS format=\"1\" id=\""<<id<<"\">"
            "<OPTION id=\"population\" name=\"Population\" type=\"integer\" default=\"200\" min=\"200\" max=\"300\" step=\"1\"/>"
            "<BINDINGS><XML option=\"population\" file=\"Data/rules.xml\" op=\"set\" selector=\"/ROOT/POP/@value\"/>"
            "</BINDINGS></SETTINGS>";
    };
    make(a,"data.first");
    make(b,"data.second");
    const auto first=load_manifest(a/manifest_filename), second=load_manifest(b/manifest_filename);
    const auto key=std::pair(std::string{},first.id), other=std::pair(std::string{},second.id);
    const auto selected=a.wstring()+L";"+b.wstring();
    const auto disk=[&](const Manifest& manifest) {return load_preset(manifest,presets).at("population");};
    const auto env=[](const wchar_t* name,const wchar_t* value) {
        expect(SetEnvironmentVariableW(name,value)!=FALSE,"Cannot set virtual XML fixture environment");
    };
    env(L"RONMODBASE_VIRTUAL_PRESET_DIR",presets.c_str());
    env(L"RONMODBASE_VIRTUAL_PACKAGE",selected.c_str());
    env(L"RONMODBASE_VIRTUAL_XML",L"solo");
    rf::Config cfg;
    auto model=[&] {
        Model m{root,exe,{},root,cfg,log,true,false};
        m.profile=root/"RONModBase.ini";
        m.read();
        m.validate();
        m.begin_preview();
        return m;
    };
    save_preset(second,presets,{{"population","270"}});
    auto initial=model();
    expect(initial.values.at(key).at("population")=="200" && initial.values.at(other).at("population")=="270",
           "Selected virtual data defaults or custom presets missing");
    auto* edits=initial.edit_values();
    edits->at(key)["population"]="250";
    edits->at(other)["population"]="260";
    initial.finish_values();
    expect(initial.changes().contains(L"data.first / population = 250") && disk(first)=="200",
           "Data preview changed the saved settings");
    expect(initial.save_as(nullptr,L"Population") && disk(first)=="250" && disk(second)=="260" &&
           !fs::exists(root/"settings"/"presets"/"package-data.first.ini"),"Wrong data preset directory");
    const auto backup=root/"recovery.bak";
    std::ofstream(backup,std::ios::binary)<<initial.recovery_snapshot();

    save_preset(first,presets,{{"population","300"}});
    auto m=model();
    expect(m.active_profile==L"Population" && m.values.at(key).at("population")=="300","Live preset not observed");
    m.load_profile(L"Standard");
    expect(m.values.at(key).at("population")=="200" && m.values.at(other).at("population")=="270" &&
           disk(first)=="300","Loading Standard skipped an inherited value or wrote the preview");
    m.undo();
    expect(!m.dirty() && m.values.at(key).at("population")=="300","Undo lost live data settings");
    m.load_profile(L"Standard");
    expect(m.apply(nullptr) && disk(first)=="200" && disk(second)=="270","Applying Standard lost data");
    m.load_profile(L"Population");
    expect(m.values.at(key).at("population")=="250" && m.values.at(other).at("population")=="260",
           "Changing the live data preset replaced a named copy");
    m.discard();
    expect(m.restore_recovery(nullptr,backup) && m.values.at(key).at("population")=="250" &&
           disk(first)=="200","Recovery did not preserve data settings in preview");
    m.discard();
    m.load_profile(L"Population");
    fs::remove(root/"Launcher.ini");
    fs::create_directory(root/"Launcher.ini");
    bool failed=false;
    try { m.apply(nullptr); } catch (const std::exception&) { failed=true; }
    expect(failed && m.dirty() && disk(first)=="200" && disk(second)=="270",
           "A late save failure leaked virtual data changes");
    fs::remove(root/"Launcher.ini");
    expect(m.apply(nullptr) && disk(first)=="250" && disk(second)=="260","Apply did not retry data writes");

    env(L"RONMODBASE_VIRTUAL_XML",L"observe");
    auto observe=model();
    observe.load_profile(L"Standard");
    expect(observe.apply(nullptr) && disk(first)=="250" && disk(second)=="260","Observation changed data presets");
    env(L"RONMODBASE_VIRTUAL_XML",L"solo");
    auto active=model();
    active.load_profile(L"Population");
    expect(active.values.at(key).at("population")=="250","Observation discarded the dormant snapshot");
    active.discard();
    const auto refuse=[&] {
        bool rejected=false;
        try { active.load_profile(L"Population"); } catch (const std::exception&) { rejected=true; }
        expect(rejected && !active.dirty() && disk(first)=="250","Invalid package selection imported data");
    };
    make(b,first.id);
    refuse();
    const auto outside=root/"foreign";
    make(outside,second.id);
    env(L"RONMODBASE_VIRTUAL_PACKAGE",outside.c_str());
    refuse();
    env(L"RONMODBASE_VIRTUAL_PACKAGE",(game/"mods"/"missing").c_str());
    refuse();
    env(L"RONMODBASE_VIRTUAL_XML",L"off");
    env(L"RONMODBASE_VIRTUAL_PACKAGE",nullptr);
    env(L"RONMODBASE_VIRTUAL_PRESET_DIR",nullptr);
}

void test_switch_presets(const fs::path& directory,rf::Log& log) {
    const auto root=directory/"switch-presets";
    rf::Config config;
    Model m{root,{}, {},root,config,log,true,false};
    m.profile=root/"RONModBase.ini";
    auto sample=row("sample","local","example");
    for (int i=0;i<151;++i) sample.package.fixes["switch_"+std::to_string(i)]=(i%2==0);
    auto other=row("other","local","different");
    other.package.fixes["unrelated"]=true;
    sample.approved=other.approved=false;
    m.rows={sample,other};
    m.validate();
    m.begin_preview();
    const std::wstring name=L"Large / 151";
    m.save_switch_preset(m.rows.front(),name);
    expect(!m.dirty() && m.switch_presets(m.rows.front())==std::vector<std::wstring>{name} &&
           m.switch_presets(m.rows.back()).empty(),"Switch preset escaped its package");
    m.edit_features(m.rows.front(),{{"switch_0",false},{"switch_1",true}},false);
    const auto before=m.snapshot();
    m.load_switch_preset(m.rows.front(),name);
    expect(m.rows.front().features.at("switch_0").requested && !m.rows.front().features.at("switch_1").requested &&
           m.rows.back().features.at("unrelated").requested && m.choices.empty() && m.consent.empty() &&
           !m.trusted(m.rows.front()),"Switch preset changed other packages, trust or activation");
    m.undo();
    expect(m.snapshot()==before,"Switch preset did not undo as one edit");
    m.rows.front().package.fixes.erase("switch_3");
    m.validate();
    bool rejected=false;
    try { m.load_switch_preset(m.rows.front(),name); } catch (const std::runtime_error&) { rejected=true; }
    expect(rejected && m.snapshot()==before,"Incompatible switch preset partially applied");
    m.delete_switch_preset(m.rows.front(),name);
    expect(m.switch_presets(m.rows.front()).empty() && m.snapshot()==before,"Deleting a preset edited the selection");
}

void test_profile_copies(const fs::path& directory,rf::Log& log) {
    const auto root=directory/"profile-copies";
    fs::create_directories(root);
    rf::Config config;
    config.large_address_aware=false;
    Model m{root,{}, {},root,config,log,true,false};
    m.profile=root/"RONModBase.ini";
    auto sample=row("sample","local","example");
    sample.package.fixes["optional_fix"]=true;
    m.rows={sample};
    m.validate();
    m.begin_preview();
    m.toggle(0,nullptr);
    rf::manager::playing=std::make_unique<Model>(m);
    const auto marker=root/"Features"/"session.pending";
    const auto clean=root/"Features"/"last-clean.bak";
    rf::manager::begin_monitored_launch();
    rf::manager::finish_monitored_launch(1,true);
    expect(fs::exists(marker) && !fs::exists(clean),"Crash promoted a failed launch");
    rf::manager::finish_monitored_launch(0,false);
    expect(fs::exists(marker) && !fs::exists(clean),"Stale confirmation accepted");
    rf::manager::finish_monitored_launch(8008,true);
    expect(!fs::exists(marker) && fs::exists(clean),"Normal menu exit rejected");
    rf::manager::begin_monitored_launch();
    rf::manager::finish_monitored_launch(0,true);
    expect(!fs::exists(marker),"Successful session left pending marker");
    const auto saved_bytes=rf::read_file(clean);
    expect(!rf::manager::recovery_intervened() && !rf::manager::authorize_handoff(),
           "No predecessor may authorize a process change");
    rf::manager::begin_monitored_launch();
    const auto legacy=rf::read_file(marker);
    expect(legacy==std::vector<std::uint8_t>{'-','1','\r','\n'},"Legacy log offset changed");
    expect(rf::manager::authorize_handoff() && !rf::manager::authorize_handoff() &&
           fs::exists(marker) && rf::read_file(clean)==saved_bytes,"Handoff lost the pending session");
    rf::manager::begin_monitored_launch();
    expect(fs::exists(marker),"No marker for the next process");
    bool blocked=false;
    try { rf::manager::begin_monitored_launch(); } catch (const std::runtime_error&) { blocked=true; }
    expect(blocked,"Pending session overwritten without handoff");
    std::ofstream(marker,std::ios::binary)<<"12\r\n";
    blocked=false;
    try { rf::manager::finish_monitored_launch(8008,true); } catch (const std::runtime_error&) { blocked=true; }
    expect(blocked && fs::exists(marker) && rf::read_file(clean)==saved_bytes,"Changed marker was consumed");
    blocked=false;
    try { rf::manager::authorize_handoff(); } catch (const std::runtime_error&) { blocked=true; }
    expect(blocked,"Foreign marker accepted during handoff");
    std::ofstream(marker,std::ios::binary)<<"-1\r\n";
    const auto warning=root/"Features"/"session.recovery";
    std::ofstream(warning,std::ios::binary)<<"-1\r\nRECOVERY v=1 reason=11\r\n";
    blocked=false;
    try { rf::manager::finish_monitored_launch(8008,true); } catch (const std::runtime_error&) { blocked=true; }
    expect(blocked && fs::exists(warning) && fs::exists(marker) && rf::read_file(clean)==saved_bytes,
           "Unrelated recovery evidence removed");
    fs::remove(warning);
    rf::manager::finish_monitored_launch(8008,true);
    expect(!fs::exists(marker) && rf::read_file(clean)==saved_bytes,"Clean handoff failed");
    rf::manager::playing.reset();
    const auto backup=root/"last-good.bak";
    std::ofstream(backup,std::ios::binary)<<m.recovery_snapshot();
    expect(m.save_as(nullptr,L"Saved"),"Failed to copy profile defaults");
    m.load_profile(L"Standard");
    expect(m.apply(nullptr),"Failed to return to Standard");
    // Both copies must keep the original inherited choices after a default changes.
    config.large_address_aware=true;
    m.rows.front().package.fixes["optional_fix"]=false;
    m.validate();
    m.load_profile(L"Saved");
    expect(!m.large_address_aware && m.rows.front().features.at("optional_fix").requested,
           "Saved profile followed a changed default");
    m.discard();
    const auto before=m.snapshot();
    m.rows.front().approved=false;
    rf::manager::accept_changes=false;
    expect(!m.restore_recovery(nullptr,backup) && m.snapshot()==before,
           "Recovery reused approval or changed the preview after refusal");
    rf::manager::accept_changes=true;
    expect(m.restore_recovery(nullptr,backup) && m.active_profile==L"Standard" &&
           m.rows.front().selected && !m.large_address_aware &&
           m.rows.front().features.at("optional_fix").requested && m.dirty(),
           "Recovery did not preview the captured selection in the active profile");
    m.discard();
    expect(m.snapshot()==before,"Recovery could not be discarded");
    std::ofstream(backup)<<"invalid";
    bool rejected=false;
    try { m.restore_recovery(nullptr,backup); } catch (const std::runtime_error&) { rejected=true; }
    expect(rejected && m.snapshot()==before,"Damaged recovery file changed the preview");
    rf::manager::accept_changes=false;
}

void test_preferences(const fs::path& root, rf::Config& config, rf::Log& log) {
    Model written{root, {}, {}, root, config, log, true, false};
    written.quick = true;
    written.set_language(Model::Language::deutsch);
    written.choices.emplace("example.zip", rf::manager::Selection{"local", std::string(64, 'a')});
    written.choices.emplace("example.workshop", rf::manager::Selection{"workshop:77", std::string(64, 'b')});
    written.save();

    Model loaded{root, {}, {}, root, config, log, true, false};
    loaded.read();
    expect(loaded.german && loaded.language == Model::Language::deutsch, "German preference lost");
    loaded.set_language(Model::Language::english);
    loaded.save();
    Model restored_language{root, {}, {}, root, config, log, true, true};
    restored_language.read();
    expect(!restored_language.german && restored_language.language == Model::Language::english, "English override lost");
    restored_language.set_language(Model::Language::automatic);
    expect(restored_language.german, "Auto did not restore the system language");
    expect(loaded.quick && loaded.choices.size() == 2 && loaded.choices.at("example.workshop").source == "workshop:77",
        "Saved settings or source selection did not round-trip");

    const auto path = root / "Launcher.ini";
    std::ofstream(path, std::ios::binary | std::ios::app) << "invalid last line\r\n";
    Model invalid{root, {}, {}, root, config, log, true, false};
    invalid.read();
    expect(!invalid.quick && invalid.choices.empty(), "Corrupt settings partially applied an active selection");

    std::ofstream(path, std::ios::binary | std::ios::trunc) << "\xef\xbb\xbf[launcher]\r\nquick_start = true\r\n";
    Model edited{root, {}, {}, root, config, log, true, false};
    edited.read();
    expect(edited.quick && edited.choices.empty(), "An edited INI with BOM and spaces must remain usable");
    config.large_address_aware = true;
    Model engine{root, {}, {}, root, config, log, true, false};
    engine.profile = root / L"Laa.ini";
    expect(engine.large_address_aware, "Manager inherits the profile's explicit LAA default");
    engine.choose_large_address_aware(false);
    Model remembered{root, {}, {}, root, config, log, true, false};
    remembered.profile = engine.profile;
    remembered.read_feature_preferences();
    expect(!remembered.large_address_aware, "Manager remembers explicit Stock mode for this profile");
    remembered.choose_large_address_aware(true);
    engine.read_feature_preferences();
    expect(engine.large_address_aware, "Manager can re-enable and remember LAA");
    Model other_profile{root, {}, {}, root, config, log, true, false};
    other_profile.profile = root / L"Other.ini";
    other_profile.read_feature_preferences();
    expect(other_profile.large_address_aware, "A different profile retains its own configured engine mode");
    // Saving unrelated mod preferences must not freeze an inherited engine default.
    other_profile.save_feature_preferences();
    config.large_address_aware = false;
    Model changed_default{root, {}, {}, root, config, log, true, false};
    changed_default.profile = other_profile.profile;
    changed_default.read_feature_preferences();
    expect(!changed_default.large_address_aware && !changed_default.large_address_aware_override,
        "Unrelated preference saves must preserve later profile-default changes");
    Model still_explicit{root, {}, {}, root, config, log, true, false};
    still_explicit.profile = engine.profile;
    still_explicit.read_feature_preferences();
    expect(still_explicit.large_address_aware && still_explicit.large_address_aware_override,
        "Only an explicit manager choice overrides a changed profile default");
}
}

int wmain(int argc, wchar_t** argv) {
    try {
        SetEnvironmentVariableW(L"RONMODBASE_VIRTUAL_XML",L"off");
        using rf::manager::player_help;
        expect(player_help(L"Use 1.5 units.  Details.",true)==L"Use 1.5 units." &&
               player_help(L"Übersicht.  Erklärung.")==L"Übersicht.\r\nErklärung." &&
               player_help(L"Old text. More.",true)==L"Old text. More." &&
               player_help(L"").empty(),"List summaries must preserve decimal points and legacy help");
        TestRoot root;
        rf::Log log(root.path / L"test.log");
        rf::Config config;
        Model model{root.path, {}, {}, root.path, config, log, true, false};
        if (argc==2 && std::wstring_view(argv[1])==L"--lobby-panel") {
            const auto prior=GetThreadDesktop(GetCurrentThreadId());
            const auto name=L"RMB-LobbyPanel-"+std::to_wstring(GetCurrentProcessId());
            auto desktop=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
            if (!desktop) return 77;
            if (!SetThreadDesktop(desktop)) {CloseDesktop(desktop);return 77;}
            {
                config.fixes["multiplayer_fingerprint"]=true;
                model.profile=root.path/"panel.ini";
                model.validate();
                model.begin_preview();
                rf::manager::playing=std::make_unique<Model>(model);
                rf::launcher::LobbyPanel panel;
                panel.connect(GetCurrentProcessId());
                rf::sharing::Channel game;
                game.update(true,"lobby",{},{});
                panel.refresh();
                auto window=FindWindowW(L"RONModBase.Lobby.1",nullptr);
                expect(window && IsWindowVisible(window),"Missing host panel");
                SendDlgItemMessageW(window,12,BM_CLICK,0,0);
                expect(!game.offers("lobby").full.empty(),"Host could not share full profile");
                model.feature_overrides[{"base","local"}]["additive_mods"]=true;
                model.validate();
                game.update(false,"guest",model.share(false),model.share(true));
                panel.refresh();
                expect(IsWindowEnabled(GetDlgItem(window,12)),"Cannot accept host settings");
                SendDlgItemMessageW(window,12,BM_CLICK,0,0);
                expect(rf::manager::pending_share==model.share(false),"Unexpected default offer");
                SendDlgItemMessageW(window,12,BM_CLICK,0,0);
                expect(rf::manager::pending_share.empty(),"Cancel did not clear pending settings");
                SendDlgItemMessageW(window,11,BM_CLICK,0,0);
                SendDlgItemMessageW(window,12,BM_CLICK,0,0);
                expect(rf::manager::pending_share==model.share(true),"Full import ignored");
                game.match_started();
                panel.refresh();
                expect(rf::manager::pending_share.empty(),"New match retained a pending restart");
                game.update(false,"guest",model.share(false),model.share(true));
                panel.refresh();
                SendDlgItemMessageW(window,11,BM_CLICK,0,0);
                SendDlgItemMessageW(window,12,BM_CLICK,0,0);
                game.update(false,"guest",model.share(false),{});
                panel.refresh();
                expect(rf::manager::pending_share.empty(),"Withdrawn offer remained queued");
                game.clear();
                panel.refresh();
                expect(!IsWindowVisible(window),"Stale panel after leaving the lobby");
            }
            expect(SetThreadDesktop(prior) && CloseDesktop(desktop),"Lobby test desktop cleanup failed");
            return 0;
        }
        test_selection(model);
        {
            rf::Config cfg;
            cfg.fixes["multiplayer_fingerprint"]=true;
            Model host{root.path, {}, {}, root.path, cfg, log, true, false};
            host.profile=root.path/"host.ini";
            host.rows={row("example.mod","local","example_plugin")};
            host.rows[0].package.fixes["shared_option"]=true;
            select_all(host);
            host.begin_preview();
            auto guest=host;
            guest.choices.clear();
            guest.feature_overrides[{"base","local"}]["mod_settings"]=true;
            guest.validate();
            guest.receive(host.share(false),false);
            expect(guest.base.features.at("mod_settings").requested && guest.rows.front().selected,
                "Mandatory import lost a local preference or missed a package");
            guest.receive(host.share(true),true);
            expect(guest.share(true)==host.share(true),"Full lobby profile mismatch");
            {
                auto mixed=host;
                mixed.rows[0].package.fixes["local_zoom"]=true;
                mixed.rows[0].package.rules["local_zoom"].required=false;
                mixed.validate();
                auto empty=host;
                empty.choices.clear();
                empty.validate();
                mixed.receive(empty.share(false),false);
                expect(mixed.rows[0].selected && mixed.rows[0].features.at("local_zoom").effective &&
                    !mixed.rows[0].features.at("shared_option").effective,
                    "Removing shared features should preserve guest-only zoom");
                expect(mixed.share(false)==empty.share(false),"Dormant shared features disclosed local package");
            }
            const auto directory=root.path/"restart";
            fs::create_directories(directory);
            Model fresh{directory,{},{},directory,cfg,log,true,false};
            fresh.profile=directory/"RONModBase.ini";
            fresh.rows=host.rows;
            fresh.rows[0].approved=false;
            fresh.validate();
            fresh.begin_preview();
            bool cancelled=false;
            rf::manager::accept_changes=false;
            try {fresh.accept_host(host.share(false),false);}
            catch(const std::runtime_error&) {cancelled=true;}
            expect(cancelled && !fresh.dirty() && !fs::exists(directory/"Launcher.ini"),"Transfer bypassed trust");
            fresh.rows[0].approved=true;
            rf::manager::playing=std::make_unique<Model>(fresh);
            auto divergent=fresh;
            rf::manager::playing->active_profile=L"Different preview";
            expect(!divergent.accept_host(host.share(false),false) && divergent.dirty() &&
                !fs::exists(directory/"Launcher.ini"),"Changed preview should return to manager");
            rf::manager::playing->active_profile=fresh.active_profile;
            expect(fresh.accept_host(host.share(false),false),"Restart profile not applied");
            rf::manager::playing.reset();
            Model reopened{directory,{},{},directory,cfg,log,true,false};
            reopened.profile=fresh.profile;
            reopened.rows=fresh.rows;
            reopened.read();
            reopened.read_feature_preferences();
            reopened.validate();
            reopened.begin_preview();
            expect(reopened.active_profile==L"Multiplayer 1" && reopened.share(false)==host.share(false),
                "Restart did not preserve the agreed settings");
            reopened.load_profile(L"Standard");
            expect(reopened.choices.empty(),"Import changed the previous profile");
            {
                auto source=host;
                const auto file=directory/"preferences.xml";
                std::ofstream(file)<<"<SETTINGS id=\"example.startup\" format=\"1\" plugin=\"example_plugin\">"
                    "<OPTION id=\"private_value\" type=\"integer\" name=\"Threshold\" default=\"10\" "
                    "scope=\"startup\" min=\"1\" max=\"60\" step=\"1\"/></SETTINGS>";
                source.rows[0].package.native_settings.emplace("example_plugin",file);
                source.validate();
                source.begin_preview();
                auto local=source;
                const auto key=std::pair(std::string("example_plugin"),std::string("example.startup"));
                local.values.at(key).at("private_value")="42";
                local.validate();
                expect(local.share(false)==source.share(false) && local.share(true)!=source.share(true),
                    "Implicit setting leaked into public offer");
                local.receive(source.share(false),false);
                expect(local.values.at(key).at("private_value")=="42","Ambiguous setting was overwritten");
            }
            rf::sharing::Channel launcher, plugin;
            launcher.start(GetCurrentProcessId(),{host.share(false),host.share(true)});
            plugin.update(true,"session",{},{});
            expect(plugin.offers("session").required==host.share(false) && plugin.offers("session").full.empty(),
                "Default lobby visibility must be required-only");
            launcher.allow("session",true);
            expect(plugin.offers("session").full==host.share(true) && plugin.offers("other").full.empty(),
                "Optional profile escaped the host lobby");
            plugin.update(true,"other",{},{});
            expect(plugin.offers("other").full.empty(),"New host must opt in separately");
            plugin.update(false,"guest",host.share(false),{});
            expect(launcher.view().required==host.share(false),"Guest did not receive proposal");
            plugin.clear();
            expect(launcher.view().scope.empty(),"Offer survived leaving the lobby");
            const auto prior=guest.snapshot();
            for(auto packet:{host.share(true)+"_",host.share(false),std::string("!!")}) {
                bool failed=false;
                try { guest.receive(packet,true); } catch(const std::exception&) {failed=true;}
                expect(failed && prior==guest.snapshot(),"Invalid offer changed guest state");
            }
        }
        test_launcher_language_and_paths(root.path, config, log);
        test_profiles(root.path, config, log);
        test_profile_copies(root.path, log);
        test_virtual_profiles(root.path, log);
        test_switch_presets(root.path, log);
        test_bhs_order(root.path, config, log);
        test_preferences(root.path, config, log);
        test_group_edits(root.path, log);
        test_variants(root.path, log);
        test_modes(root.path, log);
        test_rule_edits(root.path, log);
        if (argc >= 2) test_cbp_package(root.path, fs::absolute(argv[1]), log);
        if (argc >= 3) test_managed_pair(root.path, fs::absolute(argv[1]), fs::absolute(argv[2]), log);
        if (argc == 4) test_release_packages(root.path, fs::absolute(argv[1]), fs::absolute(argv[2]),
                                             fs::absolute(argv[3]), log);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
