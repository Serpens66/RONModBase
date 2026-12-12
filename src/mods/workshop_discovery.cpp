#include "mods/workshop_discovery.hpp"
#include "core/platform.hpp"

#include <algorithm>
#include <array>
#include <stdexcept>

namespace rf::workshop {
namespace {
constexpr std::uint32_t app_id = 287450;
constexpr std::uint32_t subscribed = 1;
constexpr std::uint32_t legacy = 2;
constexpr std::uint32_t installed = 4;
constexpr std::uint32_t needs_update = 8;
constexpr std::uint32_t downloading = 16;
constexpr std::uint32_t download_pending = 32;
constexpr std::uint32_t maximum_subscriptions = 100000;
constexpr std::string_view steam_api_sha256 =
    "dc204ea6ad73ae127a2f6977055f861dc9c850a3c14d66e0810b8650cc1340a0";

class SteamAppEnvironment {
    const wchar_t* name_;
    bool restore_{};
    bool was_empty_{};
public:
    explicit SteamAppEnvironment(const wchar_t* name) : name_(name) {
        constexpr std::wstring_view id = L"287450";
        std::array<wchar_t, 16> value{};
        SetLastError(ERROR_SUCCESS);
        const auto count = GetEnvironmentVariableW(name, value.data(), static_cast<DWORD>(value.size()));
        if (count) {
            if (count >= value.size() || std::wstring_view(value.data(), count) != id)
                throw std::runtime_error("Conflicting Steam App ID in the launcher environment");
            return;
        }

        const auto error = GetLastError();
        if (error != ERROR_SUCCESS && error != ERROR_ENVVAR_NOT_FOUND)
            throw std::runtime_error("Could not read the Steam App ID from the launcher environment");
        was_empty_ = error == ERROR_SUCCESS;
        if (!SetEnvironmentVariableW(name, id.data()))
            throw std::runtime_error("Could not set the Steam App ID for the Workshop query");
        restore_ = true;
    }

    ~SteamAppEnvironment() {
        if (restore_) SetEnvironmentVariableW(name_, was_empty_ ? L"" : nullptr);
    }
};

class SteamModule {
    Handle source_;
    HMODULE library_{};
public:
    explicit SteamModule(const std::filesystem::path& file)
        : source_(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                             FILE_FLAG_OPEN_REPARSE_POINT, nullptr)) {
        BY_HANDLE_FILE_INFORMATION info{};
        // Keep the inspected DLL locked against changes while Windows loads it.
        if (!source_ || !GetFileInformationByHandle(source_.get(), &info) ||
            info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT) ||
            file_handle_sha256(source_.get()) != steam_api_sha256)
            throw std::runtime_error("Workshop requires steam_api.dll from the supported EE build");
        library_ = LoadLibraryExW(file.c_str(), nullptr,
                                  LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library_) throw std::runtime_error("Could not load the verified Steam API DLL");
    }

    ~SteamModule() { if (library_) FreeLibrary(library_); }

    template<class T> T get(const char* name) const {
        const auto address = GetProcAddress(library_, name);
        if (!address) throw std::runtime_error(std::string("Steam API export unavailable: ") + name);
        return reinterpret_cast<T>(address);
    }
};

struct SteamContext {
    void (__cdecl *shutdown)();
    explicit SteamContext(const SteamModule& steam)
        : shutdown(steam.get<void (__cdecl*)()>("SteamAPI_Shutdown")) {
        const auto init = steam.get<bool (__cdecl*)()>("SteamAPI_Init");
        if (!init()) throw std::runtime_error("Steam Workshop is unavailable. Open Steam and sign in.");
    }
    ~SteamContext() { shutdown(); }
};

void* active_ugc(const SteamModule& steam) {
    // Match the flat C exports and interface versions of this DLL, not a current SDK.
    const auto interface = steam.get<void* (__cdecl*)(const char*)>("SteamInternal_CreateInterface");
    const auto user_handle = steam.get<int (__cdecl*)()>("SteamAPI_GetHSteamUser")();
    const auto pipe = steam.get<int (__cdecl*)()>("SteamAPI_GetHSteamPipe")();
    const auto client = interface("SteamClient017");
    if (!client || !user_handle || !pipe)
        throw std::runtime_error("Steam Workshop has no active client, user or pipe");

    using ClientUserInterface = void* (__cdecl*)(void*, int, int, const char*);
    const auto user = steam.get<ClientUserInterface>("SteamAPI_ISteamClient_GetISteamUser")(
        client, user_handle, pipe, "SteamUser019");
    const auto utils = steam.get<void* (__cdecl*)(void*, int, const char*)>(
        "SteamAPI_ISteamClient_GetISteamUtils")(client, pipe, "SteamUtils008");
    const auto logged_on = steam.get<bool (__cdecl*)(void*)>("SteamAPI_ISteamUser_BLoggedOn");
    const auto current_app = steam.get<std::uint32_t (__cdecl*)(void*)>("SteamAPI_ISteamUtils_GetAppID");
    if (!user || !utils || !logged_on(user) || current_app(utils) != app_id)
        throw std::runtime_error("Steam Workshop requires an online Steam account in the Rise of Nations app context");

    const auto ugc = steam.get<ClientUserInterface>("SteamAPI_ISteamClient_GetISteamUGC")(
        client, user_handle, pipe, "STEAMUGC_INTERFACE_VERSION009");
    if (!ugc) throw std::runtime_error("Steam Workshop interface is unavailable");
    return ugc;
}

std::vector<std::uint64_t> subscriptions(const SteamModule& steam, void* ugc) {
    const auto count = steam.get<std::uint32_t (__cdecl*)(void*)>("SteamAPI_ISteamUGC_GetNumSubscribedItems");
    const auto list = steam.get<std::uint32_t (__cdecl*)(void*, std::uint64_t*, std::uint32_t)>(
        "SteamAPI_ISteamUGC_GetSubscribedItems");
    const auto expected = count(ugc);
    if (expected > maximum_subscriptions) throw std::runtime_error("Steam Workshop subscription count is too large");
    if (expected == 0) return {};
    std::vector<std::uint64_t> ids(expected);
    const auto received = list(ugc, ids.data(), expected);
    if (received > expected) throw std::runtime_error("Steam Workshop returned an invalid subscription count");
    ids.resize(received);
    // Keep launch results deterministic when Steam changes the subscription order.
    std::ranges::sort(ids);
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    return ids;
}

bool path_component(const std::filesystem::path& part, const wchar_t* expected) {
    return CompareStringOrdinal(part.c_str(), -1, expected, -1, TRUE) == CSTR_EQUAL;
}
}

bool install_ready(std::uint32_t state) noexcept {
    constexpr auto required = subscribed | installed;
    constexpr auto excluded = legacy | needs_update | downloading | download_pending;
    return (state & required) == required && (state & excluded) == 0;
}

std::optional<InstalledItem> item_from_install_path(std::uint64_t id, std::string_view path) {
    if (!id || path.empty() || path.size() > 4096 || path.contains('\0')) return {};
    const auto utf8_size = static_cast<int>(path.size());
    const auto wide_size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), utf8_size, nullptr, 0);
    if (!wide_size) return {};
    std::wstring wide(wide_size, L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), utf8_size, wide.data(), wide_size))
        return {};
    auto folder = host_path(wide);
    if (!folder.is_absolute() ||
        std::ranges::any_of(folder, [](const auto& part) { return part == L".." || part == L"."; }))
        return {};
    folder = folder.lexically_normal();
    if (folder.filename().empty()) folder = folder.parent_path();
    const auto app_folder = folder.parent_path();
    const auto content_folder = app_folder.parent_path();
    const auto workshop_folder = content_folder.parent_path();
    const auto steamapps_folder = workshop_folder.parent_path();
    const auto id_string = std::to_string(id);
    if (folder.filename() != std::to_wstring(id) || app_folder.filename() != L"287450" ||
        !path_component(content_folder.filename(), L"content") ||
        !path_component(workshop_folder.filename(), L"workshop") ||
        !path_component(steamapps_folder.filename(), L"steamapps"))
        return {};
    return InstalledItem{id_string, std::move(folder)};
}

std::vector<InstalledItem> discover(const std::filesystem::path& game_exe, Log& log) {
    const SteamAppEnvironment steam_app(L"SteamAppId");
    const SteamAppEnvironment steam_game(L"SteamGameId");
    const auto dll = std::filesystem::absolute(game_exe).parent_path() / L"steam_api.dll";
    const SteamModule steam(dll);
    const SteamContext context(steam);
    auto ugc = active_ugc(steam);
    const auto get_state = steam.get<std::uint32_t (__cdecl*)(void*, std::uint64_t)>(
        "SteamAPI_ISteamUGC_GetItemState");
    const auto get_install_info = steam.get<bool (__cdecl*)(
        void*, std::uint64_t, std::uint64_t*, char*, std::uint32_t, std::uint32_t*)>(
        "SteamAPI_ISteamUGC_GetItemInstallInfo");

    std::vector<InstalledItem> ready;
    for (const auto id : subscriptions(steam, ugc)) {
        if (!id) continue;
        const auto state = get_state(ugc, id);
        if (!install_ready(state)) {
            log.write("WORKSHOP waiting or unavailable: " + std::to_string(id) + " (state " +
                      std::to_string(state) + ")");
            continue;
        }
        std::array<char, 4096> path{};
        std::uint64_t bytes{};
        std::uint32_t timestamp{};
        if (!get_install_info(ugc, id, &bytes, path.data(), static_cast<std::uint32_t>(path.size()), &timestamp))
            continue;
        const auto terminator = std::ranges::find(path, '\0');
        if (terminator == path.end() || !install_ready(get_state(ugc, id))) continue;
        try {
            auto item = item_from_install_path(id, std::string_view(path.begin(), terminator));
            if (item) {
                const auto attributes = GetFileAttributesW(item->folder.c_str());
                if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) &&
                    !(attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                    ready.push_back(std::move(*item));
                    continue;
                }
            }
        } catch (const std::runtime_error&) {
            // Path conversion under Proton can fail for a removed or unavailable library.
        }
        log.write("WORKSHOP refused invalid install folder for " + std::to_string(id));
    }
    return ready;
}
}
