#include "automatic_script_session.hpp"
#include "automatic_script_compiler.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace rf::automatic_script_session {
namespace {
namespace checkpoint = automatic_script_checkpoint;
namespace compiler = automatic_script_compiler;
namespace hooks = automatic_script_hooks;
constexpr int script_not_found = 3;
constexpr int script_compile_failed = -1;

bool same_path(const std::filesystem::path& left, const std::filesystem::path& right) noexcept {
    return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_EQUAL;
}
}

PreparedBundle::PreparedBundle(const std::filesystem::path& directory, const replay_archive::BhsBundle& bundle,
                               std::span<const SourceAlias> aliases)
    : staged_(directory, bundle), missing_(directory / L"missing-source.ronmodbase") {
    aliases_.reserve(bundle.files.size() + aliases.size());
    for (std::uint32_t index = 0; index < bundle.files.size(); ++index)
        aliases_.push_back({staged_.path(index), index});
    for (const auto& alias : aliases) {
        if (!alias.compiler_path.is_absolute() || alias.bundle_index >= bundle.files.size())
            throw std::invalid_argument("Invalid BHS resolution alias");
        const auto key = alias.compiler_path.lexically_normal();
        const auto found = std::ranges::find_if(aliases_, [&](const SourceAlias& existing) {
            return same_path(key, existing.compiler_path);
        });
        if (found == aliases_.end()) aliases_.push_back({key, alias.bundle_index});
        else if (found->bundle_index != alias.bundle_index) throw std::invalid_argument("Conflicting BHS resolution alias");
    }
    order_.reserve(bundle.roots.size() + 1);
    const compiler::Resolver resolver{this, resolve, missing_.c_str()};
    bool has_game_script = false;
    for (const auto& root : bundle.roots) {
        if (root.game_script) {
            order_.emplace_back();
            has_game_script = true;
        } else {
            order_.push_back({staged_.path(root.file_index), resolver, root.run_during_pause});
        }
    }
    if (!has_game_script) order_.emplace_back(); // Its position is immaterial when the game slot is empty.
}

const wchar_t* PreparedBundle::resolve(void* owner, std::wstring_view candidate) noexcept {
    if (candidate.empty()) return nullptr;
    const auto& bundle = *static_cast<const PreparedBundle*>(owner);
    try {
        const auto key = std::filesystem::path(candidate).lexically_normal();
        const auto found = std::ranges::find_if(bundle.aliases_, [&](const SourceAlias& alias) {
            return same_path(key, alias.compiler_path);
        });
        return found == bundle.aliases_.end() ? nullptr : bundle.staged_.path(found->bundle_index).c_str();
    } catch (const std::exception&) {
        return nullptr;
    }
}

bool Session::publish(checkpoint::State state) {
    std::vector<std::uint8_t> encoded(checkpoint::payload_size);
    if (!checkpoint::encode(state, encoded) || !bindable(state)) return false;
    clear();
    state_ = std::move(state);
    return true;
}

bool Session::bindable(const checkpoint::State& state) const noexcept {
    const auto exists = [this](const auto& script) {
        const auto bound = compiler::bind(image_, script.file_index, script.name).name != nullptr;
        if (!bound && error_) error_(script.name, script_not_found);
        return bound;
    };
    return std::ranges::all_of(state.before, exists) && std::ranges::all_of(state.after, exists) &&
        std::ranges::all_of(state.owned_indices, [this](auto index) {
            return !compiler::source_name(compiler::at_index(image_, index)).empty();
        });
}

bool Session::prepare(std::span<const PreparedScript> order, StartPolicy policy, Compiled compiled, void* owner) {
    if (!state_.owned_indices.empty() || !state_.before.empty() || !state_.after.empty() ||
        std::ranges::count_if(order, [](const auto& entry) { return entry.source.empty(); }) != 1)
        return false;
    const auto revision = revision_;
    checkpoint::State prepared;
    auto* accepted = &prepared.before;
    for (const auto& entry : order) {
        if (entry.source.empty()) {
            accepted = &prepared.after;
            continue;
        }
        auto result = compiler::compile(image_, entry.source, entry.resolver);
        if (revision != revision_) return false;
        // The native compiler may still have installed Includes on failure.
        // Keep those records out of unrelated unqualified VM lookups.
        state_.owned_indices.insert(state_.owned_indices.end(), result.added_files.begin(), result.added_files.end());
        if (result.root) {
            accepted->push_back({result.root->file_index, std::move(result.root->scenario), entry.run_while_paused});
            if (compiled) compiled(owner, entry);
        } else {
            if (error_) error_(entry.source.native(), script_compile_failed);
            if (policy == StartPolicy::require_all || revision != revision_) return false;
        }
    }
    prepared.owned_indices = state_.owned_indices;
    return publish(std::move(prepared));
}

bool Session::restore(std::span<const std::uint8_t> bytes) {
    auto state = checkpoint::decode(bytes);
    if (state && publish(std::move(*state))) return true;
    clear();
    return false;
}

bool Session::save(std::span<std::uint8_t> bytes) const {
    return checkpoint::encode(state_, bytes);
}

void Session::clear() noexcept {
    ++revision_;
    state_ = {};
}

bool Session::owns(const void* file) const noexcept {
    return file && std::ranges::any_of(state_.owned_indices, [this, file](auto index) {
        return compiler::at_index(image_, index) == file;
    });
}

void Session::dispatch(hooks::Phase phase, hooks::Position position) {
    if (dispatching_) return;
    struct DispatchScope {
        bool& active;
        explicit DispatchScope(bool& value) noexcept : active(value) { active = true; }
        ~DispatchScope() { active = false; }
    } scope(dispatching_);
    const auto revision = revision_;
    const auto& scripts = position == hooks::Position::before_game_script ? state_.before : state_.after;
    for (std::size_t i = 0; revision == revision_ && i < scripts.size(); ++i) {
        const auto& script = scripts[i];
        if (phase == hooks::Phase::solo_pause && !script.run_while_paused) continue;
        const auto binding = compiler::bind(image_, script.file_index, script.name);
        const auto invoke = phase == hooks::Phase::simulation ? invoke_ : nullptr;
        const auto status = binding.name ? hooks::run_exact(binding.name, binding.file, invoke) : script_not_found;
        // A BHS command can close a world. No later call may use the previous registry.
        if (status && error_ && revision == revision_) error_(script.name, status);
    }
}

}
