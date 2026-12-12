#include "platform.hpp"
#include <bcrypt.h>
#include <array>
#include <fstream>
#include <stdexcept>
#include <utility>
#include <memory>
#include <mutex>

namespace rf {
namespace {
struct RuntimeLogState { std::unique_ptr<Log> log; std::mutex mutex; };
RuntimeLogState& runtime_log_state() {
    // Pinned hooks may report during shutdown; no CRT destructor may invalidate
    // their logger or mutex. Reconfiguration still closes the previous log normally.
    static auto* state=new RuntimeLogState;
    return *state;
}
}
void configure_runtime_log(const std::filesystem::path& path) {
    auto& state=runtime_log_state();
    std::scoped_lock lock(state.mutex); state.log=std::make_unique<Log>(path);
}
void runtime_event(std::string_view message) noexcept {
    // Diagnostics must not throw through a game callback. Native exceptions are untouched.
    try { auto& state=runtime_log_state(); std::scoped_lock lock(state.mutex); if(state.log) state.log->write(message); }
    catch(...) { OutputDebugStringA("RoNFixes: runtime log write failed\n"); }
}
Handle::~Handle() { if (*this) CloseHandle(value_); }
Handle::Handle(Handle&& other) noexcept : value_(std::exchange(other.value_, nullptr)) {}
Handle& Handle::operator=(Handle&& other) noexcept {
    if (this != &other) { if (*this) CloseHandle(value_); value_ = std::exchange(other.value_, nullptr); }
    return *this;
}
std::wstring module_path(HMODULE module) {
    std::wstring result(32768, L'\0');
    const auto length = GetModuleFileNameW(module, result.data(), static_cast<DWORD>(result.size()));
    if (!length || length == result.size()) throw std::runtime_error("GetModuleFileNameW failed");
    result.resize(length); return result;
}
std::wstring quote_argument(std::wstring_view value) {
    std::wstring result = L"\"";
    std::size_t slashes = 0;
    for (auto c : value) {
        if (c == L'\\') { ++slashes; continue; }
        result.append(slashes * (c == L'\"' ? 2 : 1), L'\\');
        if (c == L'\"') result += L'\\';
        result += c; slashes = 0;
    }
    result.append(slashes * 2, L'\\'); result += L'\"'; return result;
}
std::filesystem::path host_path(std::wstring_view value) {
    if(!value.empty() && value.front()==L'/') {
        // Ask this very Wine/Proton prefix for its mapping; never assume drive Z:.
        using Convert=wchar_t* (__cdecl*)(const char*);
        auto convert=reinterpret_cast<Convert>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"wine_get_dos_file_name"));
        if(!convert) throw std::runtime_error("Unix path requires Wine path conversion");
        auto unix_path=utf8(value); auto converted=convert(unix_path.c_str());
        if(!converted) throw std::runtime_error("Wine could not map Unix path");
        std::filesystem::path result(converted); HeapFree(GetProcessHeap(),0,converted); return result;
    }
    return std::filesystem::path(value);
}
std::string utf8(std::wstring_view value) {
    if (value.empty()) return {};
    const int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (!length) throw std::runtime_error("Invalid UTF-16");
    std::string result(length, '\0');
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), result.data(), length, nullptr, nullptr)) throw std::runtime_error("UTF-8 conversion failed");
    return result;
}
namespace {
class Sha256 {
    std::vector<UCHAR> hash_object_;
    BCRYPT_ALG_HANDLE provider_{};
    BCRYPT_HASH_HANDLE hash_{};

    void close() noexcept {
        if (hash_) BCryptDestroyHash(hash_);
        if (provider_) BCryptCloseAlgorithmProvider(provider_, 0);
    }
public:
    Sha256() {
        try {
            if (BCryptOpenAlgorithmProvider(&provider_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
                throw std::runtime_error("SHA256 provider failed");
            DWORD length{}, returned{};
            if (BCryptGetProperty(provider_, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&length),
                                  sizeof(length), &returned, 0) < 0)
                throw std::runtime_error("SHA256 property failed");
            hash_object_.resize(length);
            if (BCryptCreateHash(provider_, &hash_, hash_object_.data(), length, nullptr, 0, 0) < 0)
                throw std::runtime_error("SHA256 create failed");
        } catch (...) {
            close();
            throw;
        }
    }

    ~Sha256() { close(); }
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;

    void update(std::span<const std::uint8_t> bytes) {
        while (!bytes.empty()) {
            const auto count = static_cast<ULONG>((std::min)(bytes.size(), std::size_t{1 << 20}));
            if (BCryptHashData(hash_, const_cast<PUCHAR>(bytes.data()), count, 0) < 0)
                throw std::runtime_error("SHA256 update failed");
            bytes = bytes.subspan(count);
        }
    }

    std::string finish() {
        std::array<UCHAR, 32> digest{};
        if (BCryptFinishHash(hash_, digest.data(), static_cast<ULONG>(digest.size()), 0) < 0)
            throw std::runtime_error("SHA256 finish failed");
        constexpr char hex[] = "0123456789abcdef";
        std::string result;
        for (auto value : digest) {
            result += hex[value >> 4];
            result += hex[value & 15];
        }
        return result;
    }
};
}

std::string sha256(std::span<const std::uint8_t> bytes) {
    Sha256 hash;
    hash.update(bytes);
    return hash.finish();
}
std::vector<std::uint8_t> read_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) throw std::runtime_error("Cannot open " + utf8(path.wstring()));
    auto length = input.tellg();
    if (length < 0 || length > 512 * 1024 * 1024) throw std::runtime_error("Invalid/oversized binary");
    std::vector<std::uint8_t> data(static_cast<std::size_t>(length)); input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()))) throw std::runtime_error("File read failed");
    return data;
}
std::string file_sha256(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot open " + utf8(path.wstring()));
    Sha256 hash;
    std::array<std::uint8_t, 64 * 1024> buffer{};
    while (input) {
        input.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
        hash.update(std::span(buffer).first(static_cast<std::size_t>(input.gcount())));
    }
    if (!input.eof() || input.bad()) throw std::runtime_error("File read failed: " + utf8(path.wstring()));
    return hash.finish();
}
std::string file_handle_sha256(HANDLE handle) {
    Sha256 hash;
    std::array<std::uint8_t, 64 * 1024> buffer{};
    DWORD count{};
    do {
        if (!ReadFile(handle, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr))
            throw std::runtime_error("File read failed");
        hash.update(std::span(buffer).first(count));
    } while (count != 0);
    return hash.finish();
}
std::string stable_file_sha256(const std::filesystem::path& path) {
    // Used out of process on finished artifacts. Reject a live writer or rename
    // for the duration of the hash.
    Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (!file) throw std::runtime_error("Cannot open a stable file: " + utf8(path.wstring()));
    if (GetFileType(file.get()) != FILE_TYPE_DISK)
        throw std::runtime_error("Expected a file on disk: " + utf8(path.wstring()));
    return file_handle_sha256(file.get());
}
std::string environment_description() {
    using Version = const char* (__cdecl*)();
    auto ntdll = GetModuleHandleW(L"ntdll.dll");
    auto wine = reinterpret_cast<Version>(GetProcAddress(ntdll, "wine_get_version"));
    std::string result = wine ? "Wine " + std::string(wine()) : "Windows";
    wchar_t proton[1024]{};
    const auto count = GetEnvironmentVariableW(L"STEAM_COMPAT_TOOL_PATHS", proton, 1024);
    if (count && count < 1024) result += "; STEAM_COMPAT_TOOL_PATHS=" + utf8(proton);
    return result;
}
Log::Log(const std::filesystem::path& path) {
    if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path());
    file_ = Handle(CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file_) throw std::runtime_error("Cannot open log");
}
void Log::write(std::string_view message) {
    std::string line = std::string(message) + "\r\n"; DWORD count{};
    if (!WriteFile(file_.get(), line.data(), static_cast<DWORD>(line.size()), &count, nullptr) || count != line.size()) throw std::runtime_error("Log write failed");
    FlushFileBuffers(file_.get());
}
}
