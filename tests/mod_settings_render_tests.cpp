#include "mods/mod_settings_render.hpp"
#include "mods/mod_settings_deploy.hpp"
#include "core/platform.hpp"
#include "fixes/additive_mods/rules.hpp"

#include <objbase.h>
#include <array>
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
void rejects(Action action, std::string_view expected) {
    try { action(); }
    catch (const std::exception& error) {
        check(std::string_view(error.what()).contains(expected), error.what());
        return;
    }
    throw std::runtime_error("Expected settings rendering to fail");
}

class Fixtures {
public:
    fs::path directory;
    Fixtures() {
        GUID id{};
        std::array<wchar_t, 40> buffer{};
        check(SUCCEEDED(CoCreateGuid(&id)) && StringFromGUID2(id, buffer.data(), static_cast<int>(buffer.size())),
              "Could not create fixture ID");
        directory = fs::current_path() / (L"mod_settings_render_" + std::wstring(buffer.data()));
        check(fs::create_directory(directory), "Could not create fixture directory");
        check(fs::create_directory(directory / "Data"), "Could not create Data directory");
        check(fs::create_directory(directory / "scenario"), "Could not create scenario directory");
    }
    ~Fixtures() {
        std::error_code error;
        for (const auto* name : {"Data/example.xml", "scenario/test.bhs", "ronmodbase-settings.xml",
                                 "ronfixes-info.xml", "Data/unchanged.xml", "Data", "scenario", "mods"})
            fs::remove(directory / name, error);
        fs::remove(directory, error);
    }

    void put(const fs::path& path, std::string_view text) const {
        std::ofstream output(directory / path, std::ios::binary | std::ios::trunc);
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        check(static_cast<bool>(output), "Could not write fixture template");
    }
};

constexpr char manifest_xml[] =
    "<SETTINGS id=\"serp.renderer\" format=\"1\">"
      "<OPTION id=\"minutes\" type=\"integer\" name=\"Time\" default=\"10\" min=\"1\" max=\"60\" step=\"1\"/>"
      "<OPTION id=\"limit\" type=\"integer\" name=\"Limit\" default=\"100\" min=\"50\" max=\"200\" step=\"1\"/>"
      "<OPTION id=\"cost\" type=\"decimal\" name=\"Cost\" default=\"40\" min=\"20\" max=\"120\" step=\"0.5\"/>"
      "<BINDINGS>"
        "<BHS option=\"minutes\" file=\"scenario/test.bhs\"/>"
        "<XML option=\"limit\" file=\"Data/example.xml\" selector=\"/ROOT/LIMIT/@value\" op=\"set\"/>"
        "<XML option=\"cost\" file=\"Data/example.xml\" selector=\"/ROOT/UNIT/COST\" op=\"scale-cost\" "
          "count=\"2\" reference=\"40\"/>"
      "</BINDINGS>"
    "</SETTINGS>";
constexpr char rules[] =
    "\xef\xbb\xbf<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n"
    "<ROOT><!-- keep --><LIMIT value=\"100 pop cap\"/><UNIT><COST>2f/3m</COST></UNIT>"
    "<UNIT><COST>1g/1g</COST></UNIT></ROOT>\r\n";
constexpr char script[] =
    "/* int date = 10; // @ron-setting minutes */\r\n"
    "scenario {\r\n"
    "  static int minutes_per_age = 10; // @ron-setting minutes\r\n"
    "  static int other = 10;\r\n"
    "}\r\n";
}

int main() try {
    const Fixtures fixtures;
    fixtures.put(manifest_filename, manifest_xml);
    fixtures.put("Data/example.xml", rules);
    fixtures.put("scenario/test.bhs", script);
    const auto manifest = load_manifest(fixtures.directory / manifest_filename);
    const auto defaults = render_artifacts(fixtures.directory, manifest);
    check(defaults.size() == 2 && defaults[0].relative_path == fs::path(L"Data\\example.xml") &&
          defaults[1].relative_path == fs::path(L"scenario\\test.bhs"), "Unexpected rendered file list");
    check(defaults[0].bytes == rules, "Default XML output changed its bytes");
    check(defaults[1].bytes == script, "Default script output changed its bytes");

    const Values settings{{"minutes", "12"}, {"limit", "130"}, {"cost", "60.0"}};
    const auto modified = render_artifacts(fixtures.directory, manifest, settings);
    const auto repeated = render_artifacts(fixtures.directory, manifest, settings);
    check(modified[0].bytes.starts_with("\xef\xbb\xbf<?xml") &&
          modified[0].bytes.contains("<!-- keep -->") && modified[0].bytes.contains("130 pop cap") &&
          modified[0].bytes.contains("3f/5m") && modified[0].bytes.contains("2g/2g"), "Wrong rendered XML");
    check(modified[1].bytes.contains("minutes_per_age = 12; // @ron-setting minutes") &&
          modified[1].bytes.contains("static int other = 10;") && modified[1].bytes.contains("date = 10;"),
          "BHS renderer touched unrelated text");
    check(modified[0].bytes == repeated[0].bytes && modified[1].bytes == repeated[1].bytes,
          "Repeated render changed results or source bytes");

    const Fixtures game;
    const auto unrelated = std::string("<ROOT><UNRELATED/></ROOT>");
    fixtures.put("Data/unchanged.xml", unrelated);
    const auto prepared = prepare_package(fixtures.directory, manifest, settings);
    const auto standard = prepare_package(fixtures.directory, manifest);
    const auto normalized = prepare_package(fixtures.directory, manifest,
                                            {{"minutes", "12"}, {"limit", "130"}, {"cost", "60"}});
    check(!fs::exists(game.directory / "mods") && prepared.files.size() == 3 && prepared.rendered.size() == 2,
          "Preparation must be independent of deployment and keep unbound assets separate");
    check(prepared.source_digest.size() == 64 && prepared.source_digest == standard.source_digest &&
          prepared.digest.size() == 64 && prepared.digest != standard.digest &&
          prepared.digest == normalized.digest && prepared.bound_values.at("cost") == "60" &&
          prepared.network_mode == rf::additive_mods::NetworkMode::networked,
          "Package identities did not distinguish original bytes and normalized profiles");
    for (const auto& artifact : modified)
        check(prepared.files.at(artifact.relative_path) == artifact.bytes,
              "Snapshot and direct disk rendering disagreed");
    check(standard.files.at(L"Data\\example.xml") == rules && standard.files.at(L"scenario\\test.bhs") == script &&
          prepared.files.at(L"Data\\unchanged.xml") == unrelated && !prepared.files.contains(L"info.xml"),
          "Preparation leaked settings across profiles or added deployment metadata");

    auto inputs = standard.files;
    inputs.at(L"Data\\example.xml").replace(inputs.at(L"Data\\example.xml").find("keep"), 4, "upstream");
    const auto staged = render_artifacts(RenderRequest{inputs, manifest, settings});
    check(staged[0].bytes.contains("upstream") && staged[0].bytes.contains("130 pop cap") &&
          staged[1].bytes == modified[1].bytes && inputs.at(L"Data\\example.xml").contains("100 pop cap"),
          "Rendering must consume the supplied bytes without mutating them or reopening the package");
    inputs.erase(L"scenario\\test.bhs");
    rejects([&] { render_artifacts(RenderRequest{inputs, manifest, settings}); }, "missing from package snapshot");
    inputs.emplace(L"scenario\\test.bhs", std::string(script) + '\0');
    rejects([&] { render_artifacts(RenderRequest{inputs, manifest, settings}); }, "encoding is unsupported");
    fixtures.put("Data/unchanged.xml", "<ROOT><CHANGED/></ROOT>");
    const auto updated = prepare_package(fixtures.directory, manifest, settings);
    check(updated.source_digest != prepared.source_digest && updated.digest != prepared.digest,
          "Unbound asset changes were lost from the package identity");
    fixtures.put("Data/unchanged.xml", unrelated);

    const auto output = deploy_configured_package(game.directory, fixtures.directory, manifest, settings);
    const auto script_dir = output / "scenario";
    struct OutputCleanup {
        fs::path directory;
        fs::path script_directory;
        ~OutputCleanup() {
            std::error_code error;
            for (const auto& entry : fs::directory_iterator(script_directory, error))
                fs::remove(entry.path(), error);
            for (const auto* name : {"Data/example.xml", "Data/unchanged.xml", "info.xml",
                                     "ronmodbase-match-settings.txt", "ronfixes-info.xml", "Data", "scenario"})
                fs::remove(directory / name, error);
            fs::remove(directory, error);
        }
    } cleanup{output, script_dir};
    const auto contents = [](const fs::path& file) {
        const auto bytes = rf::read_file(file);
        return std::string(bytes.begin(), bytes.end());
    };
    check(deploy_configured_package(game.directory, fixtures.directory, manifest, settings) == output,
          "The same settings did not reuse the prepared package");
    check(contents(output / L"Data/example.xml") == modified[0].bytes &&
          contents(output / L"Data/unchanged.xml") == unrelated && contents(fixtures.directory / "Data/example.xml") == rules,
          "Configured package did not preserve the source and unrelated files");
    const auto script_files = fs::directory_iterator(script_dir);
    check(script_files != fs::directory_iterator{} &&
          script_files->path().filename() != "test.bhs" &&
          contents(script_files->path()) == modified[1].bytes, "Configured BHS did not have unique verified output");
    check(output.filename().wstring().ends_with(rf::additive_mods::to_wide(prepared.digest.substr(0, 12))) &&
          contents(script_files->path()) == prepared.files.at(L"scenario\\test.bhs") &&
          contents(output / L"Data/example.xml") == prepared.files.at(L"Data\\example.xml") &&
          contents(output / "ronmodbase-match-settings.txt") == prepared.settings,
          "Export must use the exact pre-rename prepared bytes and digest");
    check(contents(output / "info.xml").contains(script_files->path().filename().string()),
          "Configured native package manifest did not list the generated script");
    check(contents(output / "ronmodbase-match-settings.txt") ==
          "RONMODBASE-MATCH-SETTINGS-1\r\nserp.renderer\r\ncost=60\r\nlimit=130\r\nminutes=12\r\n",
          "Configured package must retain normalized bound values");

    auto mixed = manifest;
    mixed.options.front().network_mode = rf::additive_mods::NetworkMode::clientside;
    rejects([&] { deploy_configured_package(game.directory, fixtures.directory, mixed, settings); },
            "separate NetworkMode=0 overlay");
    fixtures.put("ronfixes-info.xml", "<ROOT format=\"2\"><INFO id=\"demo.local\" name=\"Local\" "
                 "description=\"Fixture\" version=\"1.0.0\" networkMode=\"0\"/></ROOT>");
    const auto local = prepare_package(fixtures.directory, mixed, settings);
    check(local.network_mode == rf::additive_mods::NetworkMode::clientside &&
          local.digest != prepared.digest && local.source_digest == prepared.source_digest,
          "Network mode must enter the final identity independently of file content");
    const auto local_output = deploy_configured_package(game.directory, fixtures.directory, mixed, settings);
    const OutputCleanup local_cleanup{local_output, local_output / "scenario"};
    check(rf::additive_mods::load_mod_metadata(local_output / "ronfixes-info.xml").network_mode ==
          rf::additive_mods::NetworkMode::clientside, "Configured local package lost its network mode");

    auto bad = manifest;
    bad.bindings.back().selector = L"/ROOT/ABSENT";
    rejects([&] { prepare_package(fixtures.directory, bad); }, "different number of targets");
    bad = manifest;
    bad.bindings.back().count = 1;
    rejects([&] { render_artifacts(fixtures.directory, bad); }, "different number of targets");
    bad = manifest;
    bad.bindings.push_back(bad.bindings.back());
    rejects([&] { render_artifacts(fixtures.directory, bad); }, "Overlapping XML settings bindings");
    rejects([&] { prepare_package(fixtures.directory, bad); }, "Overlapping XML settings bindings");
    bad = manifest;
    bad.bindings.front().file = "scenario/CON.extra.bhs";
    rejects([&] { prepare_package(fixtures.directory, bad); }, "Invalid path component");
    bad.bindings.front().file = "../outside.bhs";
    rejects([&] { render_artifacts(fixtures.directory, bad); }, "Invalid path component");
    fixtures.put("scenario/test.bhs", "static int minutes_per_age = 11; // @ron-setting minutes\r\n");
    rejects([&] { render_artifacts(fixtures.directory, manifest); }, "does not match the declared default");
    fixtures.put("scenario/test.bhs", "static int minutes_per_age = 10 + 3; // @ron-setting minutes\r\n");
    rejects([&] { render_artifacts(fixtures.directory, manifest); }, "single integer literal");
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
