#include "core/config.hpp"
#include "core/platform.hpp"
#include "mods/mod_settings.hpp"
#include "mods/mod_settings_dialog.hpp"
#include "mods/mod_settings_paths.hpp"
#include "mods/named_presets.hpp"
#include "mods/mod_settings_widget.hpp"
#include "mods/workshop_packages.hpp"

#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using namespace rf::mod_settings;

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

struct PrivateDesktop {
    HDESK previous{GetThreadDesktop(GetCurrentThreadId())};
    HDESK desktop{};
    ~PrivateDesktop() {
        if (!desktop) return;
        SetThreadDesktop(previous);
        CloseDesktop(desktop);
    }
};

enum class Action { cancel, save, reset, change_switch, change_native, store_copy, load_copy };
struct DialogAction {
    Action action;
    bool initialized{}, control_ready{};
    std::size_t field_index{};
    int switch_value{};
    HWND window{};
    bool expired{};
};
DialogAction* pending{};

// Drive only the fixture thread's own dialog. No input events or desktop switch are needed.
LRESULT CALLBACK send_dialog_action(int code, WPARAM wparam, LPARAM lparam) {
    if (code == HC_ACTION && pending && !pending->initialized) {
        const auto& call = *reinterpret_cast<const CWPRETSTRUCT*>(lparam);
        if (call.message == WM_INITDIALOG) {
            pending->initialized = true;
            pending->window = call.hwnd;
            const auto view = GetDlgItem(call.hwnd, 100);
            const auto field = GetDlgItem(view, 1000 + static_cast<int>(pending->field_index));
            pending->control_ready = field != nullptr;
            if (pending->action == Action::reset)
                SendMessageW(call.hwnd, WM_COMMAND, 101, 0);
            if (pending->action == Action::change_switch || pending->action == Action::change_native) {
                const auto value = pending->action == Action::change_switch ? pending->switch_value : 31;
                pending->control_ready = field && setting_widgets().set_value(field, value);
            }
            if (pending->action == Action::store_copy || pending->action == Action::load_copy) {
                pending->control_ready = field && SetDlgItemTextW(call.hwnd, 103, L"Größere Karte");
                if (pending->action == Action::store_copy) {
                    pending->control_ready = pending->control_ready && setting_widgets().set_value(field, 52);
                    SendMessageW(call.hwnd, WM_COMMAND, 105, 0);
                    PostMessageW(call.hwnd, WM_COMMAND, IDCANCEL, 0);
                } else {
                    SendMessageW(call.hwnd, WM_COMMAND, 104, 0);
                }
            }
            if (pending->control_ready && pending->action != Action::cancel && pending->action != Action::store_copy)
                PostMessageW(call.hwnd, WM_COMMAND, IDOK, 0);
            if (!pending->control_ready || pending->action == Action::cancel || pending->action == Action::change_native)
                PostMessageW(call.hwnd, WM_COMMAND, IDCANCEL, 0);
        }
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

void CALLBACK close_stalled_dialog(HWND, UINT, UINT_PTR, DWORD) {
    if (!pending) return;
    pending->expired = true;
    if (pending->window) PostMessageW(pending->window, WM_CLOSE, 0, 0);
}

template <typename Callback>
auto with_dialog(Action action, Callback callback, std::size_t field_index = 0, int switch_value = 0) {
    DialogAction selected{action, false, false, field_index, switch_value};
    const auto hook = SetWindowsHookExW(WH_CALLWNDPROCRET, send_dialog_action, nullptr, GetCurrentThreadId());
    check(hook != nullptr, "Could not install fixture's thread-local dialog observer");
    struct Watch {
        HHOOK hook;
        UINT_PTR timer{};
        ~Watch() {
            pending = nullptr;
            if (timer) KillTimer(nullptr, timer);
            UnhookWindowsHookEx(hook);
        }
    } cleanup{hook};
    pending = &selected;
    cleanup.timer = SetTimer(nullptr, 0, 5000, close_stalled_dialog);
    check(cleanup.timer != 0, "Could not arm fixture dialog timeout");
    const auto result = callback();
    check(!selected.expired, "Standard dialog did not complete its action");
    check(selected.initialized && selected.control_ready, "Standard dialog did not create its selected field");
    return result;
}

void verify_virtual_editor(const fs::path& root) {
    check(fs::create_directory(root), "Pilot editor fixture exists");
    const auto source = root / "mods" / "Example";
    const auto profile = root / "RONModBase.ini";
    fs::create_directories(source / "Data");
    std::ofstream(source / "info.xml") << "<ROOT><FILES complete=\"1\"/></ROOT>";
    std::ofstream(source / "Data/rules.xml") << "<ROOT><TEST value=\"20\"/></ROOT>";
    std::ofstream(source / manifest_filename) << R"xml(<SETTINGS format="1" id="pilot.editor">
        <OPTION id="amount" name="Amount" type="integer" default="20" min="1" max="40" step="1"/>
        <BINDINGS><XML option="amount" file="Data/rules.xml" op="set" selector="/ROOT/TEST/@value"/></BINDINGS>
        </SETTINGS>)xml";
    const auto original = rf::stable_file_sha256(source / "Data/rules.xml");
    const auto manifest = load_manifest(source / manifest_filename);
    check(SetEnvironmentVariableW(L"LOCALAPPDATA", root.c_str()) &&
          SetEnvironmentVariableW(L"RONMODBASE_VIRTUAL_XML", L"solo") &&
          SetEnvironmentVariableW(L"RONMODBASE_VIRTUAL_PACKAGE", source.c_str()),
          "Could not select the fixture package");
    SetEnvironmentVariableW(L"RONMODBASE_VIRTUAL_PRESET_DIR", nullptr);
    const auto open = [&] { edit_package_settings(nullptr, root, profile, source); return true; };
    with_dialog(Action::cancel, open);
    check(!fs::exists(root / "RONModBase"), "Cancel rendered a preview");
    with_dialog(Action::change_native, open);
    check(load_preset(manifest, preset_directory(profile, {})).at("amount") == "31",
          "Virtual XML editor did not save its preset");
    check(fs::is_directory(root / "RONModBase/VirtualXML") &&
          std::distance(fs::directory_iterator(root / "mods"), fs::directory_iterator{}) == 1,
          "Virtual editor generated an extra visible mod or no cache");
    check(rf::stable_file_sha256(source / "Data/rules.xml") == original, "Virtual editor modified its template");
    SetEnvironmentVariableW(L"RONMODBASE_VIRTUAL_XML", nullptr);
    with_dialog(Action::change_native, open);
    check(std::distance(fs::directory_iterator(root / "mods"), fs::directory_iterator{}) == 2,
          "Turning off the pilot did not restore the normal export");
    fs::remove_all(root);
}

void verify_switch_editor() {
    const std::array switches{
        StartupSwitch{"patch_test", L"Patch test", L"Paused unless Mixed is active.", false, true, true},
        StartupSwitch{"other_test", L"Another feature", L"", true, false, false},
    };
    const auto open = [&] { return edit_startup_switches(nullptr, L"Fixture", switches, true); };
    check(!with_dialog(Action::cancel, open), "Cancel returned edits");
    const auto unchanged = with_dialog(Action::save, open);
    check(unchanged && !unchanged->reset && unchanged->changes.empty(), "Unchanged Save wrote overrides");
    const auto reset = with_dialog(Action::reset, open);
    check(reset && reset->reset && reset->changes.empty(), "Reset didn't restore inherited profile values");
    const auto changed = with_dialog(Action::change_switch, open);
    check(changed && !changed->reset && changed->changes.size() == 1 && !changed->changes.at("patch_test"),
          "Edited Boolean not returned correctly");
}

void verify_cbp_switches(const fs::path& package_root) {
    const auto cbp = rf::workshop::inspect_local(package_root);
    check(cbp && cbp->id == "roncbpexe" && cbp->fixes.size() == 23, "Expected the built 23-feature CBP package");
    std::vector<StartupSwitch> switches;
    for (const auto& [id, value] : cbp->fixes) {
        const std::wstring name(id.begin(), id.end());
        switches.push_back({id, name, L"", value, value, value});
    }
    const auto open = [&] { return edit_startup_switches(nullptr, L"RONCBPExe", switches, true); };
    for (std::size_t index = 0; index < switches.size(); ++index) {
        auto& current = switches[index];
        const auto initial = current.selected;
        std::cout << "Checking " << current.id << std::endl;
        for (const auto value : {!initial, initial}) {
            const auto update = with_dialog(Action::change_switch, open, index, value);
            check(update && !update->reset && update->changes.size() == 1 && update->changes.at(current.id) == value,
                  "CBP checkbox selected the wrong feature or value");
            current.selected = value;
        }
    }
    std::cout << "All 23 packaged CBP checkboxes accepted both user choices\n";
}

void verify_native_editor(const fs::path& root) {
    check(fs::create_directory(root), "Could not create fresh fixture directory");
    constexpr std::string_view plugin = "fixture_plugin";
    const auto profile = root / "test.ini";
    const auto dll = root / "plugins" / "fixture_plugin.dll";
    const auto manifest_file = native_manifest(profile, plugin);
    const auto preset_path = preset_directory(profile, plugin);
    fs::create_directories(dll.parent_path());
    fs::create_directories(manifest_file.parent_path());
    std::ofstream(dll) << "The standalone editor must never load this";
    std::ofstream(manifest_file) <<
        "<SETTINGS id=\"fixture.startup\" format=\"1\" plugin=\"fixture_plugin\">"
        "<OPTION id=\"startup_value\" type=\"integer\" name=\"Threshold\" default=\"10\" "
        "scope=\"startup\" min=\"1\" max=\"60\" step=\"1\"/>"
        "</SETTINGS>";

    const auto config = rf::parse_config("[plugins]\nfixture_plugin=false\nmissing=true\n");
    const auto plugins = configured_native_plugins(profile, config);
    check(plugins == std::vector<std::string>{"fixture_plugin"}, "Wrong configured plugin selection");
    with_dialog(Action::change_native, [&] {
        edit_configured_native_settings(nullptr, profile, plugins, true);
        return 0;
    });
    const auto manifest = load_manifest(manifest_file);
    const auto preset = load_preset(manifest, preset_path);
    check(preset.at("startup_value") == "31", "Shared typed preset not persisted");

    const auto managed_manifest = dll.parent_path() / "fixture_plugin.settings.xml";
    fs::copy_file(manifest_file, managed_manifest);
    save_preset(manifest, preset_path, {{"startup_value", "42"}});
    with_dialog(Action::change_native, [&] {
        edit_managed_native_settings(nullptr, profile, managed_manifest, plugin, true);
        return 0;
    });
    check(load_preset(manifest, preset_path).at("startup_value") == "31",
        "The managed dialog must edit the same typed preset without loading the package DLL");

    DraftValues draft;
    const auto edit = [&] {
        edit_managed_native_settings(nullptr, profile, managed_manifest, plugin, true, &draft);
        return 0;
    };
    with_dialog(Action::store_copy, edit);
    check(draft.empty(), "Saving a named preset should not apply the draft");
    constexpr auto name = L"Größere Karte";
    check(named::list(profile, manifest) == std::vector<std::wstring>{name}, "Preset not listed");
    check(named::load(profile, manifest, name).at("startup_value") == "52", "Named preset lost edited value");
    with_dialog(Action::load_copy, edit);
    check(draft.at({manifest.plugin, manifest.id}).at("startup_value") == "52", "Named preset not loaded into preview");
    check(load_preset(manifest, preset_path).at("startup_value") == "31", "Preview changed active preset");
    for (const auto invalid : {L"", L" ", L"..", L"..\\other", L"x:y", L"file.", L"foo/bar", L"CON~1"})
        check(!named::valid(invalid), "Unsafe preset name accepted");
    auto updated = manifest;
    updated.options.front().maximum = 40;
    bool rejected = false;
    try { (void)named::load(profile, updated, name); }
    catch (const std::runtime_error&) { rejected = true; }
    check(rejected, "A stale preset bypassed current manifest bounds");
    auto other = manifest;
    other.id = "fixture.second";
    check(named::list(profile, other).empty(), "Preset crossed manifest boundaries");
    save_preset(other, named::slot(profile, other, name), {{"startup_value", "18"}});
    named::erase(profile, manifest, name);
    check(named::list(profile, manifest).empty() && named::load(profile, other, name).at("startup_value") == "18",
          "Deleting a preset changed another manifest");
    named::erase(profile, other, name);

    std::error_code error;
    const std::array paths{named::root(profile, manifest), preset_path / "package-fixture.startup.ini", preset_path, preset_path.parent_path(),
        preset_path.parent_path().parent_path(), manifest_file, manifest_file.parent_path(),
        manifest_file.parent_path().parent_path(),
        root / "settings", managed_manifest, dll, dll.parent_path(), root};
    for (const auto& path : paths) fs::remove(path, error);
}
}

int wmain(int argc, wchar_t** argv) try {
    const auto name = L"RONSettingsFixture-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
        std::to_wstring(GetTickCount64());
    PrivateDesktop desktop;
    desktop.desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop.desktop && GetLastError() == ERROR_ACCESS_DENIED) {
        std::cout << "A separate Windows desktop is unavailable in this environment\n";
        return 77;
    }
    check(desktop.desktop && SetThreadDesktop(desktop.desktop), "Could not open private desktop");
    verify_switch_editor();
    verify_native_editor(fs::current_path() / name);
    if (argc == 2) verify_cbp_switches(argv[1]);
    verify_virtual_editor(fs::current_path() / (L"ui-" + std::to_wstring(GetCurrentProcessId())));
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
