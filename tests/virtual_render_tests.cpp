#include "mods/virtual_render.hpp"
#include "fixes/additive_mods/rules.hpp"
#include "core/platform.hpp"

#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using namespace rf::mod_settings;

void check(bool good, const char* message) {
    if (!good) throw std::runtime_error(message);
}

template<class Action>
void rejects(Action action, std::string_view expected) {
    try { action(); }
    catch (const std::exception& e) {
        if (std::string_view(e.what()).contains(expected)) return;
        throw;
    }
    throw std::runtime_error("Virtual XML unexpectedly accepted an invalid package");
}

void put(const fs::path& path, std::string_view bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    check(static_cast<bool>(out), "Cannot write virtual render fixture");
}

struct Fixture {
    fs::path root = fs::current_path() / (L"virtual-render-" + std::to_wstring(GetCurrentProcessId()));
    Fixture() { check(fs::create_directory(root), "Cannot create virtual render fixture"); }
    ~Fixture() {
        std::error_code error;
        fs::remove_all(root, error);
    }
};

constexpr char definition[] = R"xml(<SETTINGS id="virtual.multi" format="1">
 <OPTION id="cap" name="Cap" type="integer" default="200" min="100" max="300" step="1"/>
 <OPTION id="other" name="Other" type="integer" default="40" min="10" max="60" step="1"/>
 <BINDINGS>
  <XML option="cap" file="Data/rules.xml" op="set" selector="/ROOT/CAP/@value"/>
  <XML option="other" file="Data/rules.xml" op="set" selector="/ROOT/OTHER"/>
  <XML option="cap" file="Data/unitrules.xml" op="set" selector="/ROOT/CAP/@value"/>
  <XML option="cap" file="Data/buildingrules.xml" op="set" selector="/ROOT/CAP/@value"/>
  <XML option="cap" file="Data/techrules.xml" op="set" selector="/ROOT/CAP/@value"/>
  <XML option="cap" file="Data/resourcerules.xml" op="set" selector="/ROOT/CAP/@value"/>
 </BINDINGS>
</SETTINGS>)xml";

std::string doc(std::string_view tag) {
    return "\xef\xbb\xbf<ROOT><!--" + std::string(tag) + "--><CAP value=\"200\"/><OTHER>40</OTHER></ROOT>";
}

void install(const fs::path& package) {
    fs::create_directories(package / "Data");
    put(package / "info.xml", "<ROOT/>");
    put(package / manifest_filename, definition);
    for (const auto* name : {"rules.xml", "unitrules.xml", "buildingrules.xml", "techrules.xml", "resourcerules.xml"})
        put(package / "Data" / name, doc(name));
    for (const auto* name : {"rules.xml.7", "rules.xml.10", "rules.xml.12", "rules.xml.16", "unitrules.xml.7"})
        put(package / "Data" / name, doc(name));
}

// Exercise real file sizes and document structures without shipping or editing game data.
void stock(const fs::path& data) {
    Fixture fixture;
    fs::create_directory(fixture.root / "Data");
    put(fixture.root / "info.xml", "<ROOT/>");
    put(fixture.root / manifest_filename, R"xml(<SETTINGS id="virtual.stock" format="1">
 <OPTION id="sample" name="Test" type="integer" default="200" min="1" max="3000" step="1"/>
 <BINDINGS>
  <XML option="sample" file="Data/rules.xml" op="set" selector="/ROOT/CONSTANTS/POP_CAP/@entry7"/>
  <XML option="sample" file="Data/unitrules.xml" op="set" selector="/ROOT/UNIT[1]/HITS"/>
  <XML option="sample" file="Data/buildingrules.xml" op="set" selector="/BUILDINGS/BUILDING[1]/HITS"/>
  <XML option="sample" file="Data/techrules.xml" op="set" selector="/ROOT/TECH[1]/JOB_TIME"/>
  <XML option="sample" file="Data/resourcerules.xml" op="set" selector="/ROOT/RESOURCES/RESOURCE[1]/X_SIZE"/>
 </BINDINGS>
</SETTINGS>)xml");
    const auto manifest = load_manifest(fixture.root / manifest_filename);
    for (const auto& binding : manifest.bindings)
        fs::copy_file(data / binding.file.filename(), fixture.root / binding.file);
    const auto rendered = render_virtual_package(fixture.root, manifest, {{"sample","2347"}});
    // MSXML can normalize whitespace when serializing modified documents.
    // Compare two edited generations so both went through the same serialization.
    const auto reference = render_virtual_package(fixture.root, manifest, {{"sample","351"}});
    check(rendered.files.size() == 5, "A stock document was dropped");
    for (const auto& [relative, bytes] : rendered.files) {
        const auto original = read_package_asset(fixture.root, relative, 8*1024*1024);
        const auto marker = relative.filename() == "rules.xml" ? "entry7=\"" :
            relative.filename() == "techrules.xml" ? "<JOB_TIME>" :
            relative.filename() == "resourcerules.xml" ? "<X_SIZE>" : "<HITS>";
        auto expected = reference.files.at(relative);
        const auto start = relative.filename() == "rules.xml" ? expected.find("<POP_CAP ") : 0;
        const auto pos = expected.find(marker,start);
        check(pos != expected.npos, "Missing stock target");
        const auto begin = pos + std::string_view(marker).size();
        const auto end = expected.find_first_not_of("0123456789",begin);
        check(end != expected.npos && expected.substr(begin,end-begin) == "351", "Wrong stock target");
        expected.replace(begin,end-begin,"2347");
        check(bytes == expected && bytes != original, "Stock edit touched unexpected bytes");
    }
}

void run() {
    Fixture fixture;
    const auto package = fixture.root / "A";
    const auto other = fixture.root / "B";
    install(package);
    install(other);
    const auto data = package / "Data";
    const auto base = data / "rules.xml";
    const auto variant = data / "rules.xml.10";
    const auto manifest = load_manifest(package / manifest_filename);
    const Values settings{{"cap", "250"}, {"other", "45"}};
    const auto render = [&] { return render_virtual_package(package, manifest, settings); };
    const auto digest = [&] { return virtual_source_digest(package, manifest); };
    const auto defaults = render_virtual_package(package, manifest);
    const auto prepared = render();
    check(prepared.files.size() == 10 && prepared.source_digest == digest() &&
          prepared.source_digest == defaults.source_digest && prepared.digest != defaults.digest &&
          prepared.digest == render_virtual_package(other, manifest, settings).digest,
          "Unexpected package count or install-dependent identity");
    for (const auto& [path, bytes] : prepared.files) {
        const auto name = path.filename().string();
        check(defaults.files.at(path) == doc(name) && bytes.starts_with("\xef\xbb\xbf") &&
              bytes.contains("<!--" + name + "-->") && bytes.contains("value=\"250\"") &&
              bytes.contains(name.starts_with("rules.xml") ? ">45</OTHER>" : ">40</OTHER>"),
              "Lost original language, BOM or per-file binding group");
        check(read_package_asset(package, path, 8192) == doc(name), "Rendering changed an original file");
    }
    check(!prepared.files.contains(L"Data\\unitrules.xml.10"), "Absent translations were synthesized");

    // Sidecars and unrelated assets remain under the control of the original package.
    put(data / "rules.patch.xml", "not a full XML document");
    put(data / "rules.patch.xml.7", "bad patch");
    put(data / "unbound.xml", "<BROKEN>");
    fs::create_directory(package / "scenario");
    put(package / "scenario" / "independent.bhs", "scenario {}");
    fs::create_directory(package / "art");
    put(package / "art" / "unused.tga", "unused");
    check(render().digest == prepared.digest && digest() == prepared.source_digest,
          "An unbound source changed the full-file selection");
    fs::remove(base);
    rejects(render, "patch-only");
    put(base, doc("rules.xml"));

    const auto time = fs::last_write_time(variant);
    put(variant, doc("rules.xml.11"));
    fs::last_write_time(variant, time);
    check(digest() != prepared.source_digest && render().digest != prepared.digest,
          "Localized change at the same timestamp and length was missed");
    fs::remove(variant);
    check(digest() != prepared.source_digest && render().files.size() == 9, "Removed translation survived");
    put(variant, "<ROOT>");
    rejects(render, "rules.xml.10");
    put(variant, "<ROOT><CAP value=\"200\"/></ROOT>");
    rejects(render, "different number of targets");
    put(variant, doc("invalid \xff"));
    rejects(render, "Invalid UTF-8");
    put(variant, "<?xml-stylesheet type=\"text/xsl\" href=\"a.xsl\"?><ROOT/>");
    rejects(render, "self-contained");
    put(variant, "<ROOT xmlns:xi=\"http://www.w3.org/2001/XInclude\"/>");
    rejects(render, "self-contained");
    put(variant, doc("rules.xml.10"));
    check(render().digest == prepared.digest, "A failed variant prevented a later valid render");

    put(package / "info.xml", "<ROOT changed=\"1\"/>");
    check(digest() != prepared.source_digest, "info.xml was not tracked");
    put(package / "info.xml", "<ROOT/>");
    put(package / manifest_filename, std::string(definition) + " ");
    check(digest() != prepared.source_digest, "Manifest change was not tracked");
    put(package / manifest_filename, definition);
    put(package / "ronfixes-info.xml", R"xml(<ROOT format="2"><INFO id="virtual.local" name="Local" description="Test" version="1.0.0" networkMode="0"/></ROOT>)xml");
    check(digest() != prepared.source_digest, "Network declaration was not tracked");
    rejects(render, "network-relevant");
    fs::remove(package / "ronfixes-info.xml");

    auto bad = manifest;
    const auto try_bad = [&] { render_virtual_package(package, bad, settings); };
    bad.options.front().network_mode = rf::additive_mods::NetworkMode::clientside;
    rejects(try_bad, "network modes differ");
    bad = manifest;
    bad.bindings.back().kind = BindingKind::bhs_integer;
    bad.bindings.back().file = "scenario/independent.bhs";
    rejects(try_bad, "BHS");
    bad = manifest;
    for (const auto* name : {"Data/rules.patch.xml", "Data/rules.xml.7", "Data/../Data/rules.xml",
                             "Data/unbound.xml", "info.xml", "D:\\Data\\rules.xml"}) {
        bad.bindings.back().file = name;
        rejects(try_bad, "Unsupported virtual XML binding");
        rejects([&] { virtual_source_digest(package, bad); }, "Unsupported virtual XML binding");
    }
    bad = manifest;
    bad.bindings.push_back(bad.bindings.front());
    rejects(try_bad, "Overlapping XML");
    bad.bindings.clear();
    rejects(try_bad, "with bindings");
    check(render().digest == prepared.digest, "Rejected inputs leaked into a later render");
}
}

int wmain(int argc, wchar_t** argv) try {
    if (argc == 2) stock(argv[1]);
    else run();
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
