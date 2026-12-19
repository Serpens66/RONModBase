#include "automatic_script_runtime.hpp"

#include "local_game_message.hpp"
#include "replay_playback.hpp"
#include "replay_recording.hpp"
#include "simulation_work.hpp"

#include <algorithm>
#include <format>
#include <stdexcept>
#include <utility>
#include <objbase.h>

namespace rf::automatic_script_runtime {
namespace {
namespace fs = std::filesystem;
namespace hooks = automatic_script_hooks;
using automatic_script_session::StartPolicy;
using multiplayer_fingerprint::BhsLobbyOffer;
Runtime* active{};

struct Preflight {
    std::uintptr_t base;
    ~Preflight() { automatic_script_compiler::discard_preflight(base); }
};

bool equal_path(const fs::path& a, const fs::path& b) noexcept {
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

fs::path within(const fs::path& path, const fs::path& directory) {
    auto part = path.begin();
    for (const auto& parent : directory) {
        if (part == path.end() || !equal_path(*part, parent)) return {};
        ++part;
    }
    fs::path relative;
    for (; part != path.end(); ++part) relative /= *part;
    return relative;
}

bool starts_with(const fs::path& path, std::wstring_view first) {
    return !path.empty() && path.begin()->native() == first;
}
}

Runtime::Runtime(std::uintptr_t base, const automatic_scripts::Order& order,
    const fs::path& executable, hooks::Invoke invoke)
    : base_(base), game_directory_(executable.parent_path()), session_(base, error, invoke) {
    for (const auto& entry : order) {
        if (entry.path.empty()) local_order_.emplace_back();
        else if (entry.enabled)
            local_order_.push_back({fs::path(std::u8string(entry.path.begin(), entry.path.end())),
                {this, nullptr, nullptr, observe_localization}, entry.run_while_paused});
    }
    if (local_order_.empty()) local_order_.emplace_back();
}

void Runtime::bind() noexcept {
    active = this;
    if (local_order_.size() > 1) {
        try { runtime_event(std::format("BHS profile: {} active additional script(s)", local_order_.size() - 1)); }
        catch (const std::exception&) {}
    }
    hooks::bind({this,
        [](void* owner, hooks::Phase phase, hooks::Position position) noexcept {
            auto& runtime = *static_cast<Runtime*>(owner);
            if (phase == hooks::Phase::simulation && position == hooks::Position::before_game_script &&
                !runtime.startup_messages_.empty()) {
                // Setup runs before the game HUD receives messages. Report skipped files in the first frame.
                const auto messages = std::exchange(runtime.startup_messages_, {});
                for (const auto& message : messages) show_local_game_message(runtime.base_, message.c_str());
            }
            try { runtime.session_.dispatch(phase, position); }
            catch (const std::exception& cause) { runtime_event(cause.what()); }
        },
        [](void* owner, const void* file) noexcept { return static_cast<Runtime*>(owner)->session_.owns(file); },
        [](void* owner) noexcept { return static_cast<Runtime*>(owner)->fresh_setup(); },
        [](void* owner) noexcept { static_cast<Runtime*>(owner)->close(); }});
    replay_recording::bind_bhs_sources([](std::uintptr_t game, auto& bundle) noexcept {
        if (!active || active->active_game_ != reinterpret_cast<const void*>(game)) {
            // Embedded saves already carry the native registry and the RONModBase checkpoint.
            const auto* live = active ? simulation_work::live_game(active->base_) : nullptr;
            std::uint16_t save_name_length{};
            if (live && reinterpret_cast<std::uintptr_t>(live) == game)
                std::memcpy(&save_name_length, live + 0x53c + 8, sizeof(save_name_length));
            return !active || !active->session_.has_sources() || save_name_length != 0;
        }
        bundle = active->active_bundle_;
        return !active->session_.has_sources() || bundle != nullptr;
    });
    replay_playback::enable_bhs_restore(true);
}

void Runtime::unbind() noexcept {
    if (active != this) return;
    replay_playback::enable_bhs_restore(false);
    replay_recording::bind_bhs_sources(nullptr);
    hooks::bind({});
    active = nullptr;
}

bool Runtime::bind_lobby(multiplayer_fingerprint::BindBhsTransfer bind) noexcept {
    return bind && bind(offer, consume) == 0;
}

BhsLobbyOffer __stdcall Runtime::offer(const multiplayer_fingerprint::BhsLobbyQuery* query,
    const std::uint8_t** bytes, std::uint32_t* size) noexcept {
    if (!active || !query || !query->lobby || !query->owner || !query->selection || !bytes || !size)
        return BhsLobbyOffer::refused;
    auto& self = *active;
    if (query->replay_manifest || self.local_order_.size() == 1) return BhsLobbyOffer::ordinary;
    // A resumed network game already carries the simulation's BHS checkpoint.
    const std::string_view selection(query->selection, query->selection_size);
    constexpr auto save_offset = 2 * sizeof(std::uint64_t);
    if (selection.size() <= save_offset) return BhsLobbyOffer::refused;
    if (selection[save_offset] != '\0') return BhsLobbyOffer::ordinary;
    try {
        if (self.offer_lobby_ != query->lobby || self.offer_owner_ != query->owner || self.offer_selection_ != selection) {
            if (query->read_only) return BhsLobbyOffer::pending;
            self.offer_bytes_.clear();
            if (self.active_game_ || !automatic_script_compiler::can_preflight(self.base_))
                return BhsLobbyOffer::pending;
            self.offer_lobby_ = query->lobby;
            self.offer_owner_ = query->owner;
            self.offer_selection_ = selection;
            runtime_event("BHS multiplayer: compiling host sources for the lobby");
            const Preflight cleanup{self.base_};
            automatic_script_session::Session compiler(self.base_, error);
            self.capturing_ = true;
            const bool compiled = compiler.prepare(self.local_order_, StartPolicy::require_all, remember_compiled, &self);
            self.capturing_ = false;
            if (compiled) {
                if (auto bundle = self.capture_bundle()) self.offer_bytes_ = replay_archive::encode_bhs_bundle(*bundle);
            }
        }
        if (!self.offer_bytes_.empty()) {
            *bytes = self.offer_bytes_.data();
            *size = static_cast<std::uint32_t>(self.offer_bytes_.size());
        }
    } catch (const std::exception& cause) {
        runtime_event(cause.what());
    }
    self.capturing_ = false;
    self.capture_failed_ = false;
    self.reads_.clear();
    self.compiled_sources_.clear();
    self.localization_pins_.clear();
    self.captured_bytes_ = 0;
    return self.offer_bytes_.empty() ? BhsLobbyOffer::refused : BhsLobbyOffer::verified;
}

std::uint32_t __stdcall Runtime::consume(std::uintptr_t game, const std::uint8_t* bytes, std::uint32_t size) noexcept {
    if (!active || !game) return 0;
    auto& self = *active;
    self.admitted_game_ = nullptr;
    self.admitted_bundle_.reset();
    self.admitted_stage_.reset();
    try {
        if (size) {
            auto bundle = replay_archive::decode_bhs_bundle(std::span(bytes, size));
            if (!bundle) return 0;
            self.admitted_bundle_ = std::make_shared<const replay_archive::BhsBundle>(std::move(*bundle));
            self.admitted_stage_ = self.stage_bundle(*self.admitted_bundle_);
        }
        self.admitted_game_ = reinterpret_cast<const void*>(game);
        return 1;
    } catch (const std::exception& cause) {
        runtime_event(cause.what());
        return 0;
    }
}

void Runtime::error(std::wstring_view name, int status) noexcept {
    try {
        if (active && !active->reported_errors_.emplace(std::wstring(name), status).second) return;
        runtime_event(std::format("BHS error {}: {}", status, utf8(name)));
        if (active) {
            auto message = (status == -1 ? "RONModBase BHS skipped: " : "RONModBase BHS error: ") +
                utf8(fs::path(name).filename().native());
            if (message.size() >= game_message_capacity) message.resize(game_message_capacity - 1);
            if (status == -1 && active->capturing_ && active->active_game_)
                active->startup_messages_.push_back(std::move(message));
            else show_local_game_message(active->base_, message.c_str());
        }
    } catch (const std::exception&) {}
}

void Runtime::close() noexcept {
    session_.clear();
    active_game_ = nullptr;
    active_bundle_.reset();
    capturing_ = false;
    capture_failed_ = false;
    reads_.clear();
    compiled_sources_.clear();
    localization_pins_.clear();
    captured_bytes_ = 0;
    reported_errors_.clear();
    startup_messages_.clear();
}

void Runtime::remember_compiled(void* owner, const automatic_script_session::PreparedScript& script) {
    static_cast<Runtime*>(owner)->compiled_sources_.push_back(script.source);
}

void __stdcall Runtime::observe(RoNFixesModFileSource source, const wchar_t* path, std::uint32_t length,
    const std::uint8_t* bytes, std::uint32_t count) noexcept {
    if (!active || !active->capturing_ || source != RF_MOD_BHS_READ || !path || !length || !bytes || !count) return;
    try {
        auto file = fs::path(std::wstring_view(path, length)).lexically_normal();
        auto& self = *active;
        const auto previous = std::ranges::find_if(self.reads_, [&](const Read& read) { return equal_path(read.source, file); });
        if (previous != self.reads_.end()) {
            self.capture_failed_ |= !std::ranges::equal(previous->bytes, std::span(bytes, count));
        } else if (count > replay_archive::max_bhs_bundle_size - self.captured_bytes_) {
            self.capture_failed_ = true;
        } else {
            self.reads_.push_back({std::move(file), {bytes, bytes + count}});
            self.captured_bytes_ += count;
        }
    } catch (const std::exception&) {
        active->capture_failed_ = true;
    }
}

void Runtime::observe_localization(void* owner, std::wstring_view name) noexcept {
    auto& self = *static_cast<Runtime*>(owner);
    if (!self.capturing_ || name.empty()) return;
    try {
        auto source = fs::absolute(fs::path(name)).lexically_normal();
        if (std::ranges::any_of(self.reads_, [&](const Read& read) { return equal_path(read.source, source); })) return;
        Handle file(CreateFileW(source.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
            FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
        if (!file) {
            const auto code = GetLastError();
            self.capture_failed_ |= code != ERROR_FILE_NOT_FOUND && code != ERROR_PATH_NOT_FOUND;
            return;
        }
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(file.get(), &size) || size.QuadPart <= 0 ||
            static_cast<std::uint64_t>(size.QuadPart) > replay_archive::max_bhs_bundle_size - self.captured_bytes_) {
            self.capture_failed_ = true;
            return;
        }
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size.QuadPart));
        DWORD count{};
        if (!ReadFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) || count != bytes.size()) {
            self.capture_failed_ = true;
            return;
        }
        self.reads_.push_back({std::move(source), std::move(bytes)});
        self.localization_pins_.push_back(std::move(file));
        self.captured_bytes_ += count;
    } catch (const std::exception&) {
        self.capture_failed_ = true;
    }
}

std::shared_ptr<const replay_archive::BhsBundle> Runtime::capture_bundle() const {
    if (capture_failed_) return {};
    auto bundle = std::make_shared<replay_archive::BhsBundle>();
    std::vector<fs::path> directories;
    std::vector<std::uint32_t> indices;
    for (const auto& script : local_order_) {
        if (script.source.empty()) continue;
        const auto parent = script.source.parent_path();
        if (std::ranges::none_of(directories, [&](const auto& existing) { return equal_path(existing, parent); }))
            directories.push_back(parent);
    }
    for (const auto& read : reads_) {
        auto key = within(read.source, game_directory_);
        if (!key.empty()) key = L"game" / key;
        else {
            for (std::size_t group = 0; group < directories.size(); ++group) {
                auto relative = within(read.source, directories[group]);
                if (!relative.empty()) {
                    key = fs::path(L"profile") / std::to_wstring(group) / relative;
                    break;
                }
            }
        }
        if (key.empty()) return {};
        indices.push_back(static_cast<std::uint32_t>(bundle->files.size()));
        bundle->files.push_back({utf8(key.generic_wstring()), read.bytes});
    }
    for (const auto& script : local_order_) {
        if (script.source.empty()) {
            bundle->roots.push_back({replay_archive::BhsRoot::native_slot, true, false});
            continue;
        }
        if (std::ranges::none_of(compiled_sources_, [&](const auto& source) { return equal_path(script.source, source); }))
            continue;
        const auto read = std::ranges::find_if(reads_, [&](const Read& item) { return equal_path(item.source, script.source); });
        if (read == reads_.end()) return {};
        bundle->roots.push_back({indices[static_cast<std::size_t>(read - reads_.begin())], false, script.run_while_paused});
    }
    if (bundle->roots.size() <= 1) return {};
    static_cast<void>(replay_archive::encode_bhs_bundle(*bundle)); // Validate before promising a replay source.
    return bundle;
}

std::unique_ptr<automatic_script_session::PreparedBundle> Runtime::stage_bundle(const replay_archive::BhsBundle& bundle) const {
    std::vector<automatic_script_session::SourceAlias> aliases;
    for (std::uint32_t index = 0; index < bundle.files.size(); ++index) {
        const auto& text = bundle.files[index].relative_path;
        const fs::path key(std::u8string(text.begin(), text.end()));
        if (starts_with(key, L"game")) {
            fs::path relative;
            for (auto component = std::next(key.begin()); component != key.end(); ++component) relative /= *component;
            aliases.push_back({game_directory_ / relative, index});
        }
    }
    GUID id{};
    std::array<wchar_t, 40> text{};
    if (CoCreateGuid(&id) != S_OK || !StringFromGUID2(id, text.data(), static_cast<int>(text.size())))
        throw std::runtime_error("Cannot create a BHS staging name");
    const auto directory = fs::temp_directory_path() / (std::wstring(L"RONModBase-bhs-") + text.data());
    return std::make_unique<automatic_script_session::PreparedBundle>(directory, bundle, aliases);
}

void Runtime::activate_bundle(std::shared_ptr<const replay_archive::BhsBundle> bundle) {
    const auto staged = stage_bundle(*bundle);
    if (!session_.prepare(staged->order(), StartPolicy::require_all))
        throw std::runtime_error("Could not compile the admitted BHS bundle");
    active_bundle_ = std::move(bundle);
}

bool Runtime::fresh_setup() noexcept {
    const auto* game = simulation_work::live_game(base_);
    if (!game || simulation_work::editing(game)) return true;
    active_game_ = game;
    const auto flags = std::to_integer<unsigned>(game[0x820]);
    try {
        if ((flags & 0x10) != 0) {
            const auto admitted = replay_playback::bhs_start_for_game(base_, game);
            if (admitted && !admitted->starts_from_save && admitted->bundle) {
                activate_bundle(admitted->bundle);
                replay_playback::confirm_bhs_start(base_, game);
            }
            return true;
        }
        if ((flags & 4) != 0) {
            if (std::exchange(admitted_game_, nullptr) != game) return local_order_.size() == 1;
            const auto staged = std::move(admitted_stage_);
            if (staged && !session_.prepare(staged->order(), StartPolicy::require_all))
                throw std::runtime_error("Could not compile the multiplayer BHS bundle");
            active_bundle_ = std::move(admitted_bundle_);
            if (staged) runtime_event("BHS multiplayer: admitted scripts ready");
            return true;
        }
        if (local_order_.size() == 1) return true;
        runtime_event(std::format("BHS startup: preparing {} additional script(s)", local_order_.size() - 1));
        capturing_ = true;
        const bool ok = session_.prepare(local_order_, StartPolicy::allow_skips, remember_compiled, this);
        capturing_ = false;
        if (!ok) throw std::runtime_error("Could not bind the automatic BHS session");
        runtime_event("BHS startup: ready");
        active_bundle_ = capture_bundle();
        if (active_bundle_) runtime_event(std::format("BHS archive: captured {} source file(s)", active_bundle_->files.size()));
        else if (!compiled_sources_.empty()) runtime_event("BHS archive: could not capture the complete source bundle");
    } catch (const std::exception& cause) {
        runtime_event(cause.what());
        if ((flags & 0x14) != 0) {
            show_local_game_message(base_, "RONModBase BHS: could not start the admitted scripts");
            return false;
        }
    }
    capturing_ = false;
    reads_.clear();
    compiled_sources_.clear();
    localization_pins_.clear();
    captured_bytes_ = 0;
    return true;
}

}
