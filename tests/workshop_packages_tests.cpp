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
}

int main() {
    try {
        validate_package_lifecycle();
        validate_invalid_packages();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
