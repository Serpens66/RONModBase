#include "mods/workshop_packages.hpp"

#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
namespace workshop = rf::workshop;
constexpr char item[] = "123456789012345";
constexpr std::string_view manifest =
    "[package]\r\nformat=1\r\nid=example.test\r\nversion=1.0.0\r\n"
    "game_build=14787288\r\nsdk_abi=1\r\n"
    "[plugins]\r\npilot=true\r\n"
    "[fixes]\r\npilot_option=false\r\n";

struct TestRoot {
    fs::path path = fs::temp_directory_path() /
        (L"ronmodbase-workshop-tests-" + std::to_wstring(GetCurrentProcessId()) +
         L"-" + std::to_wstring(GetTickCount64()));
    TestRoot() {
        if (!fs::create_directory(path)) throw std::runtime_error("Cannot create unique test directory");
    }
    ~TestRoot() { std::error_code error; fs::remove_all(path, error); }
};

void expect(bool check, const char* message) {
    if (!check) throw std::runtime_error(message);
}

template<class Operation>
void rejects(Operation operation, const char* message) {
    try { operation(); }
    catch (const std::exception&) { return; }
    throw std::runtime_error(message);
}

void write(const fs::path& path, std::string_view text) {
    std::ofstream file(path, std::ios::binary);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.close();
    expect(static_cast<bool>(file), "Could not write fixture");
}

template<class Value>
void write_pe_part(std::ofstream& file, const Value& value) {
    file.write(reinterpret_cast<const char*>(&value), sizeof(value));
}

void sample_dll(const fs::path& path, char marker, WORD machine = IMAGE_FILE_MACHINE_I386) {
    IMAGE_DOS_HEADER dos{};
    dos.e_magic = IMAGE_DOS_SIGNATURE;
    dos.e_lfanew = sizeof(dos);
    const DWORD signature = IMAGE_NT_SIGNATURE;
    IMAGE_FILE_HEADER header{};
    header.Machine = machine;
    header.Characteristics = IMAGE_FILE_DLL;
    std::ofstream file(path, std::ios::binary);
    write_pe_part(file, dos);
    write_pe_part(file, signature);
    write_pe_part(file, header);
    file.put(marker);
    file.close();
    expect(static_cast<bool>(file), "Could not write PE fixture");
}

void validate_package_lifecycle() {
    TestRoot temporary;
    const auto item_root = temporary.path / L"item";
    const auto source_dll = item_root / L"plugins" / L"pilot.dll";
    const auto source_manifest = item_root / workshop::manifest_name;
    const auto state = temporary.path / L"state";
    fs::create_directories(source_dll.parent_path());
    expect(!workshop::inspect(item, item_root), "Ordinary item was identified as native");

    write(source_manifest, manifest);
    sample_dll(source_dll, 'a');
    const auto initial = workshop::inspect(item, item_root).value();
    expect(initial.compatible() && initial.plugins.at("pilot") && !initial.fixes.at("pilot_option"),
           "Valid package not parsed");
    expect(initial.digest.size() == 64 && !workshop::is_approved(initial, state),
           "Unapproved content must remain inactive");
    rejects([&] { workshop::stage(initial, state); }, "Staging lacked a consent check");

    workshop::approve(initial, state);
    expect(workshop::is_approved(initial, state), "Consent unavailable");
    fs::path staged_dir;
    {
        const auto staged = workshop::stage(initial, state);
        staged_dir = staged.plugins;
        const auto image = staged_dir / source_dll.filename();
        expect(rf::file_sha256(image) == rf::file_sha256(source_dll), "Staged bytes differ");
        const rf::Handle write_attempt(CreateFileW(image.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                                                   nullptr, OPEN_EXISTING, 0, nullptr));
        expect(!write_attempt, "Staged DLL is writable while the session is retained");

        sample_dll(source_dll, 'b');
        const auto updated = workshop::inspect(item, item_root).value();
        expect(updated.digest != initial.digest && !workshop::is_approved(updated, state),
               "Changed DLL inherited old consent");
        rejects([&] { workshop::stage(initial, state); }, "Changed Workshop source could be staged");
        expect(rf::file_sha256(image) != rf::file_sha256(source_dll),
               "Staged game session followed the Workshop update");

        write(source_manifest, std::string(manifest) + "# metadata-only update\r\n");
        const auto metadata_update = workshop::inspect(item, item_root).value();
        expect(metadata_update.digest != updated.digest, "Metadata not covered by approval");
        workshop::approve(metadata_update, state);
        expect(workshop::is_approved(metadata_update, state) && !workshop::is_approved(initial, state),
               "Approval did not replace the previous digest");
        workshop::revoke(item, state);
        expect(!workshop::is_approved(metadata_update, state), "Revoked package remains approved");
    }
    expect(!fs::exists(staged_dir), "Session files were not cleaned up");
}

void validate_invalid_packages() {
    TestRoot temporary;
    const auto plugins = temporary.path / L"plugins";
    fs::create_directory(plugins);
    const auto source_manifest = temporary.path / workshop::manifest_name;
    const auto image = plugins / L"pilot.dll";

    sample_dll(image, 'b', IMAGE_FILE_MACHINE_AMD64);
    write(source_manifest, manifest);
    rejects([&] { workshop::inspect(item, temporary.path); }, "Wrong DLL architecture accepted");
    sample_dll(image, 'a');
    sample_dll(plugins / L"extra.dll", 'c');
    rejects([&] { workshop::inspect(item, temporary.path); }, "Extra DLL accepted");
    fs::remove(plugins / L"extra.dll");

    for (const auto unexpected : {"[dependencies]\nextra=true\n", "game_restart=true\n",
                                  "pilot_option=true\n", "[plugins]\n../../pilot=true\n"}) {
        write(source_manifest, std::string(manifest) + unexpected);
        rejects([&] { workshop::inspect(item, temporary.path); }, "Invalid manifest accepted");
    }

    auto incompatible = std::string(manifest);
    incompatible.replace(incompatible.find("sdk_abi=1"), sizeof("sdk_abi=1") - 1, "sdk_abi=2");
    write(source_manifest, incompatible);
    const auto incompatible_package = workshop::inspect(item, temporary.path).value();
    expect(!incompatible_package.compatible(), "Incompatible ABI reported supported");
    rejects([&] { workshop::approve(incompatible_package, temporary.path); }, "Incompatible ABI approved");

    write(source_manifest, manifest);
    const rf::Handle writer(CreateFileW(image.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                                        nullptr, OPEN_EXISTING, 0, nullptr));
    expect(static_cast<bool>(writer), "Could not simulate Workshop writer");
    rejects([&] { workshop::inspect(item, temporary.path); }, "Concurrent writer accepted");
    rejects([&] { workshop::inspect("../123", temporary.path); }, "Invalid item ID accepted");
}

void validate_feature_capabilities() {
    TestRoot temporary;
    const auto plugins = temporary.path / L"plugins";
    fs::create_directory(plugins);
    sample_dll(plugins / L"pilot.dll", 'a');
    const auto local_manifest = temporary.path / workshop::local_manifest_name;
    const auto workshop_manifest = temporary.path / workshop::manifest_name;
    const auto legacy = std::string(manifest) + "pilot_generator=true\r\n";
    auto format3 = legacy;
    format3.replace(format3.find("format=1"), sizeof("format=1") - 1, "format=3");

    constexpr auto capabilities =
        "[feature_claims]\r\npilot_option=integer_random_mapping, mixed_multiply_high\r\n"
        "[feature_requires]\r\npilot_generator=integer_random_mapping,mixed_multiply_high\r\n";
    write(local_manifest, format3 + capabilities);
    write(workshop_manifest, format3 + capabilities);
    const auto local = workshop::inspect_local(temporary.path).value();
    const auto shared = workshop::inspect(item, temporary.path).value();
    for (const auto* package : {&local, &shared}) {
        const auto& claim = package->claims.at("pilot_option");
        const auto& required = package->prerequisites.at("pilot_generator");
        expect(claim.capability == "integer_random_mapping" && claim.mode == "mixed_multiply_high",
               "Declared mode was not parsed");
        expect(required.capability == claim.capability && required.mode == claim.mode,
               "Declared prerequisite was not parsed");
        expect(!package->fixes.at("pilot_option") && package->fixes.at("pilot_generator"),
               "Capability metadata changed the feature defaults");
    }

    auto format4=format3;
    format4.replace(format4.find("format=3"),8,"format=4\r\ngithub=https://github.com/example/pilot/releases/");
    format4+="[minimum_versions]\r\nbase=1.0.0\r\n[rules]\r\npilot_option=General||Pilot||local\r\n";
    for (const auto bad : {"", "pilot_option=General||Again||local", "pilot_generator=General||Test||required|a+",
                           "pilot_generator=General||Test||required|pilot/value@3:1",
                           "pilot_generator=General||Test||required|pilot/value@1:bad"}) {
        write(local_manifest,format4+bad);
        rejects([&] { workshop::inspect_local(temporary.path); }, "Invalid feature rule accepted");
    }
    write(local_manifest,format4+"pilot_generator=General||Test||required|base.mod_settings+pilot_option;pilot/value@1:3");
    const auto parsed=workshop::inspect_local(temporary.path).value();
    expect(parsed.github=="example/pilot" && parsed.rules.at("pilot_generator").needs.size()==2 &&
           parsed.minimum_versions.at("base")=="1.0.0", "Feature metadata did not round-trip");

    write(local_manifest, legacy);
    const auto plain = workshop::inspect_local(temporary.path).value();
    expect(plain.claims.empty() && plain.prerequisites.empty(),
           "Old manifests must default to no capability metadata");
    expect(plain.digest != local.digest, "Capability metadata was not covered by package approval");

    write(local_manifest, legacy + capabilities);
    rejects([&] { workshop::inspect_local(temporary.path); }, "Old manifest accepted capability declarations");
    for (const auto invalid : {
            "[feature_claims]\nnot_a_fix=integer_random_mapping,mixed_multiply_high\n",
            "[feature_requires]\nnot_a_fix=integer_random_mapping,mixed_multiply_high\n",
            "[feature_claims]\npilot_option=integer_random_mapping\n",
            "[feature_claims]\npilot_option=integer_random_mapping,mixed_multiply_high,extra\n",
            "[feature_claims]\npilot_option=integer_random_mapping,../other\n",
            "[feature_claims]\npilot_option=integer_random_mapping,mixed\npilot_option=integer_random_mapping,cbp\n",
            "[feature_claims]\npilot_option=integer_random_mapping,mixed\n"
            "[feature_requires]\npilot_option=integer_random_mapping,mixed\n",
        }) {
        write(local_manifest, format3 + invalid);
        rejects([&] { workshop::inspect_local(temporary.path); }, "Invalid capability metadata accepted");
    }
}

void validate_native_setting_content() {
    TestRoot temporary;
    const auto root = temporary.path / L"item";
    const auto plugins = root / L"plugins";
    const auto file = plugins / L"pilot.settings.xml";
    const auto state = temporary.path / L"state";
    fs::create_directories(plugins);
    write(root / workshop::manifest_name, manifest);
    sample_dll(plugins / "pilot.dll", 'a');
    const auto without_settings = workshop::inspect(item, root).value();
    write(file, "<SETTINGS format=\"1\" id=\"pilot.native\" plugin=\"pilot\"/>");
    const auto package = workshop::inspect(item, root).value();
    expect(package.native_settings.at("pilot") == file && package.digest != without_settings.digest,
        "An optional native settings manifest must be included in the package approval");
    workshop::approve(package, state);
    const auto staged = workshop::stage(package, state);
    const auto staged_file = staged.plugins / file.filename();
    expect(rf::file_sha256(staged_file) == rf::file_sha256(file), "The staged settings definition differs from its approval");
    write(file, "<SETTINGS format=\"1\" id=\"pilot.modified\" plugin=\"pilot\"/>");
    const auto edited = workshop::inspect(item, root).value();
    expect(!workshop::is_approved(edited, state) && rf::file_sha256(staged_file) != rf::file_sha256(file),
        "A changed native settings definition must require approval and preserve the running session's copy");
    rejects([&] { workshop::stage(package, state); }, "Staging accepted changed settings bytes");
    write(plugins / L"unowned.settings.xml", "<SETTINGS/>");
    rejects([&] { workshop::inspect(item, root); }, "Package accepted an undeclared plugin's settings file");
}

void validate_local_plugin_assets() {
    TestRoot temporary;
    const auto root = temporary.path / L"example.test";
    const auto state = temporary.path / L"state";
    const auto assets = root / L"plugin-assets" / L"pilot";
    const fs::path map = L"pilot/mapstyles/GREATLAKES.xml";
    const fs::path texture = L"pilot/terrain art/tilesets/w_jungle.tga";
    fs::create_directories(root / L"plugins");
    sample_dll(root / L"plugins/pilot.dll", 'a');
    write(root / workshop::local_manifest_name, manifest);
    const auto without_assets = workshop::inspect_local(root).value();
    fs::create_directories(assets / L"mapstyles");
    expect(workshop::inspect_local(root)->digest == without_assets.digest, "An empty asset tree changed the approval");
    fs::create_directories(assets / L"terrain art/tilesets");
    const auto source_map = assets.parent_path() / map;
    const auto source_texture = assets.parent_path() / texture;
    write(source_map, "<MAP/>");
    write(source_texture, "tga");
    const auto package = workshop::inspect_local(root).value();
    expect(package.digest != without_assets.digest, "Asset paths and bytes were missing from approval");
    workshop::approve(package, state);

    fs::path session;
    {
        const auto staged = workshop::stage(package, state);
        session = staged.plugins.parent_path();
        expect(rf::file_sha256(staged.plugins / map) == rf::file_sha256(source_map) &&
               rf::file_sha256(staged.plugins / texture) == rf::file_sha256(source_texture),
               "The staged plugin cannot find its exact nested asset files");
        expect(!fs::exists(staged.plugins / L"GREATLAKES.xml"), "An asset escaped the plugin's sibling directory");
        write(source_map, "<MAP revision=\"2\"/>");
        const auto changed = workshop::inspect_local(root).value();
        expect(!workshop::is_approved(changed, state) &&
               rf::file_sha256(staged.plugins / map) != rf::file_sha256(source_map),
               "Changing a map inherited approval or changed a staged copy");
        rejects([&] { workshop::stage(package, state); }, "Staging accepted changed map bytes");
    }
    expect(!fs::exists(session), "The staged asset tree was retained after the session");

    const auto renamed = source_map.parent_path() / L"other.xml";
    const auto previous = workshop::inspect_local(root).value().digest;
    fs::rename(source_map, renamed);
    expect(workshop::inspect_local(root)->digest != previous, "Renaming an asset retained the previous identity");

    const auto executable = assets / L"mapstyles/pilot.dll";
    sample_dll(executable, 'b');
    rejects([&] { workshop::inspect_local(root); }, "A DLL was accepted as an asset");
    fs::remove(executable);
    fs::create_directory(assets.parent_path() / L"unowned");
    rejects([&] { workshop::inspect_local(root); }, "An undeclared plugin gained an asset directory");
}

void validate_local_package_and_metadata() {
    TestRoot temporary;
    const auto root = temporary.path / L"patch-mods" / L"example.test";
    const auto image = root / L"plugins" / L"pilot.dll";
    const auto local_manifest = root / workshop::local_manifest_name;
    const auto workshop_manifest = root / workshop::manifest_name;
    const auto state = temporary.path / L"state";
    fs::create_directories(image.parent_path());
    sample_dll(image, 'a');

    const auto with_options = [](std::string_view options) {
        auto text = std::string(manifest);
        text.insert(text.find("[plugins]"), options);
        return text;
    };
    const auto text = with_options("name=Testaufkl\xc3\xa4rung\r\n"
                                   "requires=example.base, example.assets\r\nconflicts=example.other\r\n"
                                   "github=Example/Native-Mod\r\nhomepage=https://www.moddb.com/mods/example\r\n");
    write(local_manifest, text);
    const auto local = workshop::inspect_local(root).value();
    expect(local.local && local.item_id.empty() && local.id == "example.test", "Wrong local package identity");
    expect(local.name == "Testaufkl\xc3\xa4rung" && local.github == "Example/Native-Mod" &&
           local.homepage == "https://www.moddb.com/mods/example", "Local presentation metadata missing");
    expect(local.requires_ids == std::vector<std::string>{"example.base", "example.assets"} &&
           local.conflicts == std::vector<std::string>{"example.other"}, "Package relationships missing");
    expect(!workshop::is_approved(local, state), "New local package inherited approval");
    workshop::approve(local, state);
    const auto staged = workshop::stage(local, state);
    expect(rf::file_sha256(staged.plugins / image.filename()) == rf::file_sha256(image),
           "Local staging changed DLL bytes");

    write(workshop_manifest, text);
    rejects([&] { workshop::inspect(item, root); }, "Legacy Workshop manifest accepted extended metadata");
    auto extended = text;
    extended.replace(extended.find("format=1"), sizeof("format=1") - 1, "format=2");
    write(workshop_manifest, extended);
    const auto workshop_copy = workshop::inspect(item, root).value();
    expect(!workshop_copy.local && workshop_copy.id == local.id && workshop_copy.name == local.name &&
           !workshop::is_approved(workshop_copy, state), "Workshop copy inherited the local package approval");

    sample_dll(image, 'b');
    const auto changed = workshop::inspect_local(root).value();
    expect(changed.digest != local.digest && !workshop::is_approved(changed, state),
           "New local DLL inherited approval");
    rejects([&] { workshop::stage(local, state); }, "Local staging accepted changed source");
    for (const auto invalid : {"requires=example.test\n", "requires=example.other,\n",
                               "conflicts=example.other,example.other\n", "github=Example/../redirect\n",
                               "homepage=https://www.moddb.com@other.example/mods/foo\n"}) {
        write(local_manifest, with_options(invalid));
        rejects([&] { workshop::inspect_local(root); }, "Invalid local metadata accepted");
    }
}
}

int main() {
    try {
        validate_package_lifecycle();
        validate_invalid_packages();
        validate_feature_capabilities();
        validate_local_package_and_metadata();
        validate_native_setting_content();
        validate_local_plugin_assets();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
