#pragma once

#include "automatic_script_checkpoint.hpp"
#include "automatic_script_compiler.hpp"
#include "automatic_script_hooks.hpp"
#include "mods/replay_archive.hpp"

namespace rf::automatic_script_session {

struct PreparedScript {
    std::filesystem::path source;
    automatic_script_compiler::Resolver resolver;
    bool run_while_paused{};
};

enum class StartPolicy { allow_skips, require_all };

struct SourceAlias {
    std::filesystem::path compiler_path;
    std::uint32_t bundle_index{};
};

// Keeps the source files and compiler path mapping available for the entire
// compile. The caller supplies aliases for the exact external resolutions
// confirmed at recording or lobby admission time.
class PreparedBundle {
public:
    PreparedBundle(const std::filesystem::path& directory, const replay_archive::BhsBundle& bundle,
                   std::span<const SourceAlias> aliases);
    std::span<const PreparedScript> order() const noexcept { return order_; }

private:
    static const wchar_t* resolve(void* owner, std::wstring_view candidate) noexcept;
    replay_archive::StagedBhsBundle staged_;
    std::vector<SourceAlias> aliases_;
    std::filesystem::path missing_;
    std::vector<PreparedScript> order_;
};

// The session owner calls this on the game thread after preparing sources or
// after the native save reader restores the registry. Scripts are addressed
// anew on every invocation, so no native Script pointer survives a load.
class Session {
public:
    using Error = void (*)(std::wstring_view name, int status) noexcept;
    using Compiled = void (*)(void*, const PreparedScript&);
    explicit Session(std::uintptr_t image, Error error = nullptr, automatic_script_hooks::Invoke invoke = nullptr) noexcept
        : image_(image), error_(error), invoke_(invoke) {}

    bool publish(automatic_script_checkpoint::State state);
    // The owner supplies already prepared, pinned sources. An empty source is
    // the original game script's place in the order. It keeps its native call.
    bool prepare(std::span<const PreparedScript> order, StartPolicy policy, Compiled compiled = nullptr, void* owner = nullptr);
    bool restore(std::span<const std::uint8_t> bytes);
    bool save(std::span<std::uint8_t> bytes) const;
    bool bindable(const automatic_script_checkpoint::State& state) const noexcept;
    bool has_sources() const noexcept { return !state_.owned_indices.empty(); }
    void clear() noexcept;
    bool owns(const void* file) const noexcept;
    void dispatch(automatic_script_hooks::Phase phase, automatic_script_hooks::Position position);

private:
    std::uintptr_t image_;
    Error error_;
    automatic_script_hooks::Invoke invoke_;
    std::uint64_t revision_{};
    bool dispatching_{};
    automatic_script_checkpoint::State state_;
};

}
