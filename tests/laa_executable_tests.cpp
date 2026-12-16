#include "launcher/laa_executable.hpp"
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using namespace rf;
using namespace rf::launcher;
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
template<class F> void rejects(F action, const char* message) {
    try { action(); } catch (const std::exception&) { return; }
    throw std::runtime_error(message);
}
void write(const fs::path& path, std::span<const std::uint8_t> bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.close();
    check(static_cast<bool>(out), "Could not write an owned LAA fixture");
}
struct Workspace {
    fs::path path = fs::path(module_path()).parent_path() / (L"laa-fixture-" +
        std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    fs::path source = path / L"original.exe", target = path / laa_filename;
    Workspace() { check(fs::create_directory(path), "Could not create fixture beside this test binary"); }
    ~Workspace() {
        // Flat owned fixture paths only; never recursively delete a discovered tree.
        std::error_code error;
        fs::remove(target, error);
        fs::remove(source, error);
        fs::remove(path, error);
    }
};
}
int wmain() {
    try {
        Workspace workspace;
        auto bytes = read_file(module_path());
        const auto own = inspect_pe(bytes);
        IMAGE_DOS_HEADER dos{};
        std::memcpy(&dos, bytes.data(), sizeof dos);
        const auto offset = static_cast<std::size_t>(dos.e_lfanew) + sizeof(DWORD) + offsetof(IMAGE_FILE_HEADER, Characteristics);
        std::uint16_t characteristics{};
        std::memcpy(&characteristics, bytes.data() + offset, sizeof characteristics);
        characteristics = static_cast<std::uint16_t>(characteristics & ~IMAGE_FILE_LARGE_ADDRESS_AWARE);
        std::memcpy(bytes.data() + offset, &characteristics, sizeof characteristics);
        auto derived = bytes;
        const std::uint16_t enabled = characteristics | IMAGE_FILE_LARGE_ADDRESS_AWARE;
        std::memcpy(derived.data() + offset, &enabled, sizeof enabled);
        const detail::LaaRecipe recipe{sha256(bytes), sha256(derived), own.guid, own.age, bytes.size(), offset, characteristics};
        write(workspace.source, bytes);
        rejects([&] { (void)prepare_laa_executable(workspace.source); },
            "Production must reject this arbitrary fixture despite matching PE32 and CodeView structure");
        check(!fs::exists(workspace.target), "Unsupported source must create no derivative");
        const auto stock_fixture = select_game_executable(workspace.source, false);
        check(stock_fixture.identity.sha256 == recipe.original_hash && stock_fixture.path == workspace.source,
            "The default selector retains the previous non-game Probe path");
        {
            auto prepared = detail::select_game_executable(workspace.source, true, recipe);
            check(prepared.created && prepared.path == workspace.target && prepared.identity.sha256 == recipe.derived_hash &&
                file_sha256(workspace.source) == recipe.original_hash && read_file(workspace.target) == derived,
                "Create only the exact expected derivative, retaining the actual hash and original bytes");
            auto difference = std::size_t{};
            const auto actual = read_file(workspace.target);
            for (std::size_t i = 0; i < bytes.size(); ++i) difference += bytes[i] != actual[i];
            check(difference == 1 && (bytes[offset] ^ actual[offset]) == 0x20, "Only the LAA header bit may change");
            Handle source_writer(CreateFileW(workspace.source.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                nullptr, OPEN_EXISTING, 0, nullptr));
            Handle target_writer(CreateFileW(workspace.target.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                nullptr, OPEN_EXISTING, 0, nullptr));
            check(!source_writer && !target_writer && !DeleteFileW(workspace.target.c_str()),
                "Validated source and target remain locked against writes/deletion through process ownership");
        }
        rejects([&] { (void)detail::select_game_executable(workspace.target, false, recipe); },
            "The actual selector must refuse a known LAA file when Stock is selected");
        {
            auto stock = detail::select_game_executable(workspace.source, false, recipe);
            check(stock.path == workspace.source && stock.identity.sha256 == recipe.original_hash &&
                !stock.created && !stock.source && !stock.executable && read_file(workspace.target) == derived,
                "Stock selection loads the original identity and does not create, change or use a derivative");
        }
        const auto time = fs::last_write_time(workspace.target);
        {
            auto restarted = detail::select_game_executable(workspace.source, true, recipe);
            check(!restarted.created && restarted.path == workspace.target && restarted.identity.sha256 == recipe.derived_hash &&
                fs::last_write_time(workspace.target) == time, "Reuse the exact same derivative without rewriting on a managed restart");
        }
        auto changed = derived;
        changed.back() ^= 1;
        write(workspace.target, changed);
        rejects([&] { (void)detail::prepare_laa_executable(workspace.source, recipe); }, "Reject a foreign target with an additional byte patch");
        check(read_file(workspace.target) == changed && file_sha256(workspace.source) == recipe.original_hash,
            "Never overwrite or repair an existing foreign target");
        fs::remove(workspace.target);
        check(fs::create_directory(workspace.target), "Create an owned directory collision");
        rejects([&] { (void)detail::prepare_laa_executable(workspace.source, recipe); }, "Directory collision must be refused");
        check(fs::is_directory(workspace.target), "Directory collision must remain untouched");
        fs::remove(workspace.target);
        check(CreateHardLinkW(workspace.target.c_str(), workspace.source.c_str(), nullptr) != FALSE, "Create an owned hardlink collision");
        rejects([&] { (void)detail::prepare_laa_executable(workspace.source, recipe); }, "Do not edit an alias of the original source");
        check(file_sha256(workspace.source) == recipe.original_hash, "A hardlink target must not alter the original");
        fs::remove(workspace.target);
        for (auto fault : {0, 1, 2, 3}) {
            auto wrong = recipe;
            if (fault == 0) wrong.guid[0] = wrong.guid[0] == '0' ? '1' : '0';
            if (fault == 1) ++wrong.age;
            if (fault == 2) ++wrong.coff_offset;
            if (fault == 3) wrong.derived_hash[0] = wrong.derived_hash[0] == '0' ? '1' : '0';
            rejects([&] { (void)detail::prepare_laa_executable(workspace.source, wrong); }, "Reject wrong GUID, age, patch offset or expected derivative hash");
            check(!fs::exists(workspace.target), "Invalid recipe must publish no executable");
        }
        changed = bytes;
        changed.back() ^= 1;
        write(workspace.source, changed);
        rejects([&] { (void)detail::prepare_laa_executable(workspace.source, recipe); }, "Never normalize an arbitrary patched source");
        check(read_file(workspace.source) == changed && !fs::exists(workspace.target), "Rejected source remains untouched");
        write(workspace.source, std::span(bytes).first(20));
        rejects([&] { (void)detail::prepare_laa_executable(workspace.source, recipe); }, "Reject truncated source");
        check(!fs::exists(workspace.target), "Truncation must create no derivative");
        for (const auto& entry : fs::directory_iterator(workspace.path))
            check(entry.path() == workspace.source, "No staging files may remain after the checked failures");
        std::cout << "PASS: exact derivation, reuse, locking, foreign collisions, hardlink, identity and cleanup\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
