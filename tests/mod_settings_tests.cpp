#include "mods/mod_settings.hpp"

#include <windows.h>
#include <objbase.h>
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

template<class Action>
void rejects(Action action, const char* message) {
    try { action(); }
    catch (const std::exception&) { return; }
    throw std::runtime_error(message);
}

class TestFiles {
public:
    fs::path directory;
    fs::path xml;
    fs::path preset;

    TestFiles() {
        GUID id{};
        std::array<wchar_t, 40> buffer{};
        check(SUCCEEDED(CoCreateGuid(&id)) && StringFromGUID2(id, buffer.data(), static_cast<int>(buffer.size())),
              "Could not create fixture ID");
        directory = fs::current_path() / (L"mod_settings_test_" + std::wstring(buffer.data()));
        check(fs::create_directory(directory), "Could not create fixture directory");
        xml = directory / "manifest.xml";
        preset = directory / "package-serp.settings.ini";
    }

    ~TestFiles() {
        std::error_code error;
        fs::remove(preset, error);
        fs::remove(xml, error);
        fs::remove(directory, error);
    }

    void write(std::string_view text) const {
        std::ofstream output(xml, std::ios::binary | std::ios::trunc);
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        check(static_cast<bool>(output), "Could not write fixture manifest");
    }
};

constexpr char manifest_xml[] =
    "<SETTINGS id=\"serp.settings\" format=\"1\" plugin=\"fixture_plugin\">"
      "<OPTION id=\"toggle\" type=\"boolean\" name=\"Fix\" default=\"true\"/>"
      "<OPTION id=\"minutes\" type=\"integer\" name=\"Duration\" unit=\"min\" default=\"10\" "
        "scope=\"match\" min=\"1\" max=\"60\" step=\"1\"/>"
      "<OPTION id=\"cost\" type=\"decimal\" name=\"Cost\" default=\"40.0\" "
        "scope=\"match\" min=\"-10.5\" max=\"100\" step=\"0.125\"/>"
      "<BINDINGS>"
        "<BHS option=\"minutes\" file=\"scenario/Scripts/test.bhs\"/>"
        "<XML option=\"cost\" file=\"Data/unitrules.xml\" selector=\"/ROOT/UNIT/COST\" "
          "op=\"scale-cost\" reference=\"40\" count=\"3\"/>"
      "</BINDINGS>"
    "</SETTINGS>";
}

int main() {
    try {
        TestFiles files;
        files.write(manifest_xml);
        const auto manifest = load_manifest(files.xml);
        check(manifest.id == "serp.settings" && manifest.plugin == "fixture_plugin", "Wrong manifest owner");
        check(manifest.options.size() == 3 && manifest.bindings.size() == 2, "Wrong declarations");
        check(manifest.options.front().scope == Scope::startup && manifest.options.back().scope == Scope::match,
              "Wrong scope");
        check(manifest.bindings.back().count == 3 && manifest.bindings.back().reference == 40, "Wrong XML binding");

        const auto defaults = load_preset(manifest, files.directory);
        check(defaults.at("toggle") == "true" && defaults.at("minutes") == "10" && defaults.at("cost") == "40",
              "Wrong canonical defaults");
        const auto overridden = resolve(manifest, {{"cost", "-0.125"}, {"minutes", "021"}});
        check(overridden.at("cost") == "-0.125" && overridden.at("minutes") == "21", "Wrong normalized override");
        check(numeric_value(manifest.options.back(), "40.125") == 40125, "Wrong decimal scale");
        rejects([&] { resolve(manifest, {{"cost", "40.025"}}); }, "Off-step value accepted");
        rejects([&] { resolve(manifest, {{"cost", "40.0000"}}); }, "Too many decimal places accepted");
        rejects([&] { resolve(manifest, {{"minutes", "61"}}); }, "Out-of-range value accepted");
        rejects([&] { resolve(manifest, {{"toggle", "1"}}); }, "Non-Boolean value accepted");
        rejects([&] { resolve(manifest, {{"other", "1"}}); }, "Unknown option accepted");

        save_preset(manifest, files.directory, overridden);
        check(load_preset(manifest, files.directory) == overridden, "Preset did not round-trip");
        rejects([&] { save_preset(manifest, files.directory, {{"minutes", "100"}}); }, "Saved invalid preset");
        check(load_preset(manifest, files.directory) == overridden, "Invalid preset changed persisted settings");
        save_preset(manifest, files.directory, {});
        check(load_preset(manifest, files.directory) == defaults, "Restore defaults did not round-trip");

        files.write("<!DOCTYPE SETTINGS [<!ELEMENT SETTINGS ANY>]><SETTINGS format=\"1\" id=\"serp.settings\"/>");
        rejects([&] { load_manifest(files.xml); }, "DTD accepted");
        files.write("<SETTINGS format=\"1\" id=\"serp.settings\"><OPTION id=\"x\" type=\"integer\" name=\"X\" "
            "default=\"3\" min=\"0\" max=\"10\" step=\"2\"/></SETTINGS>");
        rejects([&] { load_manifest(files.xml); }, "Invalid default accepted");
        files.write("<SETTINGS format=\"1\" id=\"serp.settings\"><OPTION id=\"x\" type=\"integer\" name=\"X\" "
            "default=\"2\" min=\"0\" max=\"10\" step=\"2\"/><BINDINGS>"
            "<BHS option=\"unknown\" file=\"scenario/Scripts/test.bhs\"/></BINDINGS></SETTINGS>");
        rejects([&] { load_manifest(files.xml); }, "Unknown binding option accepted");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
