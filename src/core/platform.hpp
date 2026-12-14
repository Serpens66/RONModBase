#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace rf {
class Handle {
    HANDLE value_ = nullptr;
public:
    Handle() = default;
    explicit Handle(HANDLE value) : value_(value) {}
    ~Handle();
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept;
    Handle& operator=(Handle&& other) noexcept;
    HANDLE get() const { return value_; }
    explicit operator bool() const { return value_ && value_ != INVALID_HANDLE_VALUE; }
};
std::wstring module_path(HMODULE module = nullptr);
std::wstring quote_argument(std::wstring_view value);
std::filesystem::path host_path(std::wstring_view value);
std::string utf8(std::wstring_view value);
class Sha256 {
    std::vector<std::uint8_t> hash_object_;
    BCRYPT_ALG_HANDLE provider_{};
    BCRYPT_HASH_HANDLE hash_{};

    void close() noexcept;
public:
    Sha256();
    ~Sha256();
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;

    void update(std::span<const std::uint8_t> bytes);
    std::string finish();
};

std::string sha256(std::span<const std::uint8_t> bytes);
std::vector<std::uint8_t> read_file(const std::filesystem::path& path);
std::string file_sha256(const std::filesystem::path& path);
// Hash from the current offset to EOF without taking ownership of the handle.
std::string file_handle_sha256(HANDLE handle);
std::string stable_file_sha256(const std::filesystem::path& path);
std::string environment_description();
class Log {
    Handle file_;
public:
    explicit Log(const std::filesystem::path& path);
    void write(std::string_view message);
};
void configure_runtime_log(const std::filesystem::path& path);
void runtime_event(std::string_view message) noexcept;
}
