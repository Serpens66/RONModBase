#pragma once

#include "core/platform.hpp"
#include <algorithm>
#include <memory>
#include <stdexcept>
#include <string_view>

namespace rf::mod_settings {

// Keep the directory chain and the verified file pinned while MSXML may reopen its name.
struct VirtualFile {
    std::filesystem::path path;
    std::string hash;
    std::vector<Handle> directories;
    Handle reader;
};

namespace virtual_cache {
namespace fs = std::filesystem;

inline bool valid_component(const std::wstring& name) {
    if (name.empty() || name.back() == L'.' || name.back() == L' ' ||
        name.find_first_of(L":<>?\"|*") != name.npos ||
        std::ranges::any_of(name, [](wchar_t c) { return c < L' '; })) return false;
    const auto stem = name.substr(0, name.find_first_of(L". "));
    const auto same = [&](const wchar_t* expected) {
        return CompareStringOrdinal(stem.c_str(), -1, expected, -1, TRUE) == CSTR_EQUAL;
    };
    if (same(L"con") || same(L"nul") || same(L"prn") || same(L"aux") ||
        same(L"conin$") || same(L"conout$")) return false;
    if (stem.size() == 4 && std::wstring_view(L"0123456789\u00b9\u00b2\u00b3").contains(stem[3]))
        return CompareStringOrdinal(stem.c_str(), 3, L"com", 3, TRUE) != CSTR_EQUAL &&
               CompareStringOrdinal(stem.c_str(), 3, L"lpt", 3, TRUE) != CSTR_EQUAL;
    return true;
}

inline void prepare_directories(VirtualFile& result) {
    const auto parent = result.path.parent_path();
    const auto drive = parent.root_name().native();
    if (!parent.is_absolute() || drive.size() != 2 || drive.back() != L':' ||
        parent.native().size() + 1 + 20 >= MAX_PATH)
        throw std::runtime_error("Virtual XML needs a short absolute local cache path");
    const auto type = GetDriveTypeW(parent.root_path().c_str());
    if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE && type != DRIVE_RAMDISK)
        throw std::runtime_error("Virtual XML cache must be on a local disk");
    const auto relative = parent.relative_path();
    for (const auto& part : relative)
        if (!valid_component(part.native())) throw std::runtime_error("Invalid virtual XML cache path");

    // Check each component before descending so an intermediate junction cannot redirect creation.
    auto path = parent.root_path();
    for (const auto& part : relative) {
        path /= part;
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES &&
            !CreateDirectoryW(path.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
            throw std::runtime_error("Cannot create virtual XML cache directory");
        Handle dir(CreateFileW(path.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        if (!dir || !GetFileInformationByHandle(dir.get(), &info) ||
            !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            throw std::runtime_error("Invalid or redirected virtual XML cache directory");
        result.directories.push_back(std::move(dir));
    }
}

// A caller may rebuild elsewhere only for a regular, single-link file. Invalid
// directory chains, redirections and unknown I/O errors remain hard failures.
struct UnusableEntry : std::runtime_error {
    UnusableEntry() : std::runtime_error("Locked or damaged virtual XML cache entry") {}
};

inline Handle verified_reader(const fs::path& path, std::size_t length, std::string_view hash, bool optional) {
    Handle file;
    bool locked = false;
    for (unsigned attempt = 0;; ++attempt) {
        file = Handle(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
        if (file) break;
        const auto error = GetLastError();
        if (optional && error == ERROR_FILE_NOT_FOUND) return {};
        // A concurrent rename can expose the new name just before releasing its DELETE handle.
        if (error != ERROR_SHARING_VIOLATION) break;
        if (attempt == 3) {
            // Metadata only. This handle must never escape as a verified reader.
            locked = true;
            file = Handle(CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            break;
        }
        Sleep(1);
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (!file || GetFileType(file.get()) != FILE_TYPE_DISK || !GetFileInformationByHandle(file.get(), &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
        info.nNumberOfLinks != 1)
        throw std::runtime_error("Locked, redirected or damaged virtual XML cache entry");
    if (locked || info.nFileSizeHigh || info.nFileSizeLow != length || file_handle_sha256(file.get()) != hash)
        throw UnusableEntry();
    return file;
}

inline std::wstring random_name() {
    std::uint8_t random[8]{};
    if (BCryptGenRandom(nullptr, random, sizeof(random), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        throw std::runtime_error("Cannot name virtual XML staging file");
    constexpr wchar_t hex[] = L"0123456789abcdef";
    std::wstring name;
    for (auto value : random) {
        name += hex[value >> 4];
        name += hex[value & 15];
    }
    return name;
}

inline void publish(const VirtualFile& result, std::string_view bytes) {
    const auto path = result.path.parent_path() / (random_name() + L".tmp");
    struct Staging {
        const fs::path& path;
        bool cleanup{};
        ~Staging() { if (cleanup) DeleteFileW(path.c_str()); }
    } stage{path};
    {
        Handle writer(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!writer) throw std::runtime_error("Cannot create virtual XML staging file");
        stage.cleanup = true;
        DWORD count{};
        if (!WriteFile(writer.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) ||
            count != bytes.size() || !FlushFileBuffers(writer.get()))
            throw std::runtime_error("Cannot write virtual XML staging file");
    }
    static_cast<void>(verified_reader(path, bytes.size(), result.hash, false));
    // Never replace another publisher's file. The caller verifies the winner in either case.
    if (MoveFileExW(path.c_str(), result.path.c_str(), MOVEFILE_WRITE_THROUGH)) stage.cleanup = false;
}

} // namespace virtual_cache

inline std::shared_ptr<const VirtualFile> cache_virtual_xml(const std::filesystem::path& cache_root,
                                                             std::string_view digest, std::string_view bytes) {
    if (digest.size() != 64 || digest.find_first_not_of("0123456789abcdef") != digest.npos)
        throw std::runtime_error("Expected a lowercase SHA-256 virtual package key");
    if (bytes.empty() || bytes.size() > 64 * 1024 * 1024 || bytes.contains('\0'))
        throw std::runtime_error("Invalid virtual XML output");
    if (!cache_root.is_absolute() || cache_root.relative_path().empty())
        throw std::runtime_error("Expected a private virtual XML cache folder");

    auto file = std::make_shared<VirtualFile>();
    file->path = cache_root / std::string(digest) / L"rules.xml";
    file->path.make_preferred();
    file->hash = sha256({reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()});
    virtual_cache::prepare_directories(*file);
    file->reader = virtual_cache::verified_reader(file->path, bytes.size(), file->hash, true);
    if (!file->reader) {
        virtual_cache::publish(*file, bytes);
        file->reader = virtual_cache::verified_reader(file->path, bytes.size(), file->hash, false);
    }
    return file;
}
}
