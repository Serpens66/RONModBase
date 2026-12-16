#include "laa_executable.hpp"
#include <array>
#include <objbase.h>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace rf::launcher {
namespace {
[[noreturn]] void fail(const char* operation) {
    throw std::runtime_error(std::string(operation) + " (Win32=" + std::to_string(GetLastError()) + ")");
}
Handle locked_file(const std::filesystem::path& path) {
    Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!file) fail("Cannot open the exact LAA executable source/target");
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file.get(), &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        throw std::runtime_error("LAA source/target must be a regular file, not a link or directory");
    return file;
}
std::vector<std::uint8_t> read_locked(HANDLE file, const detail::LaaRecipe& recipe) {
    LARGE_INTEGER size{}, zero{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 0 || static_cast<std::uint64_t>(size.QuadPart) != recipe.size ||
        recipe.size > 64 * 1024 * 1024 || recipe.size > std::numeric_limits<DWORD>::max())
        throw std::runtime_error("Unexpected LAA executable size");
    if (!SetFilePointerEx(file, zero, nullptr, FILE_BEGIN)) fail("Seek LAA executable");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(recipe.size));
    DWORD read{};
    if (!ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) || read != bytes.size())
        fail("Read locked LAA executable");
    return bytes;
}
BuildIdentity validate(std::span<const std::uint8_t> bytes, const detail::LaaRecipe& recipe, bool derived) {
    auto identity = inspect_pe(bytes);
    identity.sha256 = sha256(bytes);
    if (identity.sha256 != (derived ? recipe.derived_hash : recipe.original_hash) ||
        identity.machine != IMAGE_FILE_MACHINE_I386 || identity.guid != recipe.guid || identity.age != recipe.age)
        throw std::runtime_error("LAA executable identity mismatch; additional patches are not accepted");
    IMAGE_DOS_HEADER dos{};
    std::memcpy(&dos, bytes.data(), sizeof dos); // inspect_pe already validated the complete DOS/PE header.
    const auto offset = static_cast<std::size_t>(dos.e_lfanew) + sizeof(DWORD) + offsetof(IMAGE_FILE_HEADER, Characteristics);
    if (offset != recipe.coff_offset || offset > bytes.size() || sizeof(std::uint16_t) > bytes.size() - offset)
        throw std::runtime_error("Unexpected LAA characteristics offset");
    std::uint16_t characteristics{};
    std::memcpy(&characteristics, bytes.data() + offset, sizeof characteristics);
    if (characteristics != (recipe.characteristics | (derived ? IMAGE_FILE_LARGE_ADDRESS_AWARE : 0)))
        throw std::runtime_error("Unexpected LAA characteristics value");
    return identity;
}
struct PendingFile {
    std::filesystem::path path;
    bool owned{};
    ~PendingFile() { if (owned) DeleteFileW(path.c_str()); }
};
}
PreparedLaaExecutable detail::prepare_laa_executable(const std::filesystem::path& source, const LaaRecipe& recipe) {
    auto canonical = std::filesystem::canonical(source);
    const auto target = canonical.parent_path() / laa_filename;
    if (canonical == target || (recipe.characteristics & IMAGE_FILE_LARGE_ADDRESS_AWARE))
        throw std::runtime_error("Select the unmodified original EXE as the LAA source");
    auto source_file = locked_file(canonical);
    auto bytes = read_locked(source_file.get(), recipe);
    validate(bytes, recipe, false);
    const auto reuse = [&]() {
        auto executable = locked_file(target);
        auto identity = validate(read_locked(executable.get(), recipe), recipe, true);
        return PreparedLaaExecutable{target, std::move(identity), false, std::move(source_file), std::move(executable)};
    };
    const auto attributes = GetFileAttributesW(target.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES) return reuse();
    if (GetLastError() != ERROR_FILE_NOT_FOUND) fail("Check LAA target collision");
    const std::uint16_t characteristics = recipe.characteristics | IMAGE_FILE_LARGE_ADDRESS_AWARE;
    std::memcpy(bytes.data() + recipe.coff_offset, &characteristics, sizeof characteristics);
    validate(bytes, recipe, true);

    GUID id{};
    if (CoCreateGuid(&id) != S_OK) throw std::runtime_error("Cannot create a unique LAA staging filename");
    std::array<wchar_t, 40> name{};
    if (!StringFromGUID2(id, name.data(), static_cast<int>(name.size())))
        throw std::runtime_error("Cannot format LAA staging filename");
    PendingFile pending{target.wstring() + L".creating-" + name.data()};
    {
        Handle output(CreateFileW(pending.path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ,
            nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!output) fail("Create LAA derivative without replacing another file");
        pending.owned = true;
        DWORD written{};
        if (!WriteFile(output.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) ||
            written != bytes.size() || !FlushFileBuffers(output.get())) fail("Write LAA derivative");
        validate(read_locked(output.get(), recipe), recipe, true);
    }
    if (!MoveFileExW(pending.path.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH)) {
        const auto error = GetLastError();
        if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS) return reuse();
        SetLastError(error);
        fail("Publish LAA derivative without overwriting an existing target");
    }
    pending.owned = false;
    auto result = reuse(); // Reopen, validate and hold the final file before CreateProcess.
    result.created = true;
    return result;
}
PreparedLaaExecutable detail::select_game_executable(const std::filesystem::path& source, bool large_address_aware,
    const LaaRecipe& recipe) {
    if (large_address_aware) return detail::prepare_laa_executable(source, recipe);
    auto identity = inspect_binary(source);
    if (identity.sha256 == recipe.derived_hash)
        throw std::runtime_error("Stock mode cannot start the LAA derivative. Point --game at the original riseofnations.exe "
            "and enable larger address space in the manager or [launcher] large_address_aware=true.");
    // Preserve the existing default/Probe path; the selected host performs its own identity gate.
    return {source, std::move(identity), false, {}, {}};
}
namespace {
const detail::LaaRecipe& production_recipe() {
    static const detail::LaaRecipe recipe{ee2024_hash, ee2024_laa_hash, ee2024_guid, 1, 9925120, 0x14e, 0x0102};
    return recipe;
}
}
PreparedLaaExecutable prepare_laa_executable(const std::filesystem::path& source) {
    return detail::prepare_laa_executable(source, production_recipe());
}
PreparedLaaExecutable select_game_executable(const std::filesystem::path& source, bool large_address_aware) {
    return detail::select_game_executable(source, large_address_aware, production_recipe());
}
}
