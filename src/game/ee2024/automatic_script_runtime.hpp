#pragma once

#include "automatic_script_session.hpp"
#include "core/automatic_scripts.hpp"
#include "fixes/multiplayer_fingerprint/bhs_lobby.hpp"
#include "mods/gameplay_input_observation.hpp"
#include <set>

namespace rf::automatic_script_runtime {

class Runtime {
public:
    Runtime(std::uintptr_t base, const automatic_scripts::Order& order, const std::filesystem::path& executable,
        automatic_script_hooks::Invoke invoke);

    automatic_script_session::Session& session() noexcept { return session_; }
    void bind() noexcept;
    void unbind() noexcept;
    static void __stdcall observe(RoNFixesModFileSource source, const wchar_t* path, std::uint32_t length,
        const std::uint8_t* bytes, std::uint32_t count) noexcept;
    bool bind_lobby(multiplayer_fingerprint::BindBhsTransfer bind) noexcept;

private:
    bool fresh_setup() noexcept;
    void close() noexcept;
    void activate_bundle(std::shared_ptr<const replay_archive::BhsBundle> bundle);
    std::unique_ptr<automatic_script_session::PreparedBundle> stage_bundle(const replay_archive::BhsBundle& bundle) const;
    std::shared_ptr<const replay_archive::BhsBundle> capture_bundle() const;
    static multiplayer_fingerprint::BhsLobbyOffer __stdcall offer(const multiplayer_fingerprint::BhsLobbyQuery* query,
        const std::uint8_t** bytes, std::uint32_t* size) noexcept;
    static std::uint32_t __stdcall consume(std::uintptr_t game, const std::uint8_t* bytes, std::uint32_t size) noexcept;
    static void error(std::wstring_view name, int status) noexcept;
    static void observe_localization(void* owner, std::wstring_view path) noexcept;
    static void remember_compiled(void* owner, const automatic_script_session::PreparedScript& script);

    std::uintptr_t base_;
    std::filesystem::path game_directory_;
    std::vector<automatic_script_session::PreparedScript> local_order_;
    automatic_script_session::Session session_;
    const void* active_game_{};
    bool capture_failed_{};
    bool capturing_{};
    struct Read {
        std::filesystem::path source;
        std::vector<std::uint8_t> bytes;
    };
    std::vector<Read> reads_;
    std::vector<std::filesystem::path> compiled_sources_;
    std::vector<Handle> localization_pins_;
    std::size_t captured_bytes_{};
    std::set<std::pair<std::wstring, int>> reported_errors_;
    std::vector<std::string> startup_messages_;
    std::shared_ptr<const replay_archive::BhsBundle> active_bundle_;
    std::string offer_lobby_, offer_owner_, offer_selection_;
    std::vector<std::uint8_t> offer_bytes_;
    const void* admitted_game_{};
    std::shared_ptr<const replay_archive::BhsBundle> admitted_bundle_;
    std::unique_ptr<automatic_script_session::PreparedBundle> admitted_stage_;
};

}
