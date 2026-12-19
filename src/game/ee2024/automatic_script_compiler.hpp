#pragma once

#include "hooks/manager.hpp"
#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rf::automatic_script_compiler {

struct Source {
    std::uint32_t file_index{};
    std::wstring file;
    std::wstring scenario;
};

struct Result {
    std::optional<Source> root;
    std::vector<std::uint32_t> added_files;
};

// Borrowed only for immediate use on the game thread. Native close and load replace these objects.
struct Binding {
    const void* name{};
    const void* file{};
};

struct Resolver {
    void* owner{};
    // Both returned names must stay alive for the synchronous native call.
    // The fallback names a nonexistent file in the owned staging directory.
    const wchar_t* (*resolve)(void*, std::wstring_view) noexcept{};
    const wchar_t* missing_file{};
    void (*observe_localization)(void*, std::wstring_view) noexcept{};
};

HookRequest localization_plan(std::uintptr_t image);
std::array<HookRequest, 6> resolve_plans(std::uintptr_t image);
Result compile(std::uintptr_t image, const std::filesystem::path& logical_source, Resolver resolver = {});
bool can_preflight(std::uintptr_t image) noexcept;
void discard_preflight(std::uintptr_t image) noexcept;
bool active() noexcept;
Binding bind(std::uintptr_t image, const Source& source) noexcept;
Binding bind(std::uintptr_t image, std::uint32_t file_index, std::wstring_view name) noexcept;
const void* at_index(std::uintptr_t image, std::uint32_t file_index) noexcept;
std::wstring_view source_name(const void* script_file) noexcept;

}
