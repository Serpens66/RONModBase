#include "game/ee2024/audio_backend.hpp"

#include "core/platform.hpp"
#include "game/ee2024/selection_call.hpp"

#include <cstring>
#include <cwchar>
#include <intrin.h>

namespace rf::audio_backend {
namespace {

constexpr std::uintptr_t load_site = 0x13fc22;
constexpr std::uintptr_t native_load_slot = 0x88dc3c;
constexpr char feature[] = "audio_backend";
constexpr char xasl_sha[] = "15537b1599d267030aeae72b3183ee4ff01e43ce59badc690d7c1cc431385d67";
using NativeLoad = HMODULE (WINAPI *)(LPCWSTR);

__declspec(noinline) HMODULE WINAPI load_preferred(LPCWSTR native_name) noexcept {
    const auto base = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - load_site - 5;
    const auto load = *reinterpret_cast<const NativeLoad*>(base + native_load_slot);
    try {
        if (native_name) {
            const std::filesystem::path original(native_name);
            if (_wcsicmp(original.filename().c_str(), L"dssl.dll") == 0) {
                auto alternate = std::filesystem::absolute(original);
                alternate.replace_filename(L"xasl.dll");
                // Pin the verified DLL through the existing native loader's open.
                const Handle file(CreateFileW(alternate.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                              OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
                BY_HANDLE_FILE_INFORMATION info{};
                if (file && GetFileInformationByHandle(file.get(), &info) &&
                    !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
                    file_handle_sha256(file.get()) == xasl_sha) {
                    if (const auto module = load(alternate.c_str())) return module;
                }
                runtime_event("Audio backend: verified XASL could not be opened, using the native selection");
            }
        }
    } catch (const std::exception&) {
        runtime_event("Audio backend: XASL could not be checked, using the native selection");
    }
    return load(native_name);
}

}

HookRequest plan(std::uintptr_t base, bool prefer_xasl) {
    std::vector<std::uint8_t> expected{0xff, 0x15, 0, 0, 0, 0};
    const auto operand = base + native_load_slot;
    std::memcpy(expected.data() + 2, &operand, sizeof(operand));
    if (!prefer_xasl)
        return {"stock audio backend", load_site, std::move(expected), HookKind::guard,
                nullptr, nullptr, feature, "ronmodbase", {}, true};
    auto replacement = selection_call::bytes(base + load_site, reinterpret_cast<std::uintptr_t>(load_preferred));
    replacement.push_back(0x90);
    return {"select audio backend", load_site, std::move(expected), HookKind::bytes, nullptr, nullptr,
            feature, "ronmodbase", std::move(replacement)};
}

}
