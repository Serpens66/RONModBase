#include "runtime_observation.hpp"
#include "core/platform.hpp"

#include <algorithm>
#include <atomic>
#include <format>
#include <memory>
#include <stdexcept>
#include <utility>
#include <windows.h>

namespace rf::mods {
namespace {
namespace fs = std::filesystem;

bool same_path_part(const fs::path& a, const fs::path& b) {
    return CompareStringOrdinal(a.c_str(), static_cast<int>(a.native().size()),
                                b.c_str(), static_cast<int>(b.native().size()), TRUE) == CSTR_EQUAL;
}

bool decimal_item(std::wstring_view value) {
    return !value.empty() && value.front() != L'0' &&
        std::ranges::all_of(value, [](wchar_t c) { return c >= L'0' && c <= L'9'; });
}

std::optional<ObservedFile> from_package(fs::path::const_iterator it, const fs::path::const_iterator end,
                                         RoNFixesModOrigin origin) {
    if (it == end) return {};
    auto package = rf::utf8(it->wstring());
    fs::path relative;
    for (++it; it != end; ++it) relative /= *it;
    if (relative.empty() || !relative.has_filename()) return {};
    return ObservedFile{origin, std::move(package), rf::utf8(relative.generic_wstring())};
}

template<std::size_t size>
void copy_text(char (&target)[size], std::string_view value) {
    if (value.size() >= size) throw std::runtime_error("Observed mod path or context exceeds the SDK field");
    std::ranges::copy(value, target);
}

std::atomic<ModObservation*> recorder{};
std::atomic<bool> reported_error{};

struct LastErrorGuard {
    DWORD value = GetLastError();
    ~LastErrorGuard() { SetLastError(value); }
};

void log_event(const RoNFixesModEventV1& event) {
    // The fields contain engine data. Escape quotes, slashes and controls for
    // stable, single-line test logs without making installed paths public.
    const auto quote = [](std::string_view value) {
        std::string out = "\"";
        for (const char c : value) {
            if (c == '\\' || c == '"') out += '\\';
            if (static_cast<unsigned char>(c) < 0x20)
                out += std::format("\\u{:04x}", static_cast<unsigned>(static_cast<unsigned char>(c)));
            else out += c;
        }
        out += '"';
        return out;
    };
    runtime_event(std::format("MODOBS pid={} seq={} instance={} kind={} context={} origin={} source={} package={} file={}",
        GetCurrentProcessId(), event.sequence, event.context_instance, event.kind, quote(event.context), event.origin, event.source,
        quote(event.package), quote(event.file)));
}

void log_failure() noexcept {
    if (!reported_error.exchange(true, std::memory_order_relaxed))
        runtime_event("MODOBS record unavailable: observation failed or exceeded its bounds");
}
}

std::optional<ObservedFile> identify_observed_mod(const fs::path& game_root, const fs::path& absolute_file) {
    if (!absolute_file.is_absolute()) return {};
    const auto file = absolute_file.lexically_normal();
    const auto mods = (game_root / L"mods").lexically_normal();
    const auto match = std::ranges::mismatch(mods, file, same_path_part);
    if (match.in1 == mods.end())
        return from_package(match.in2, file.end(), RF_MOD_ORIGIN_LOCAL);

    // In a Steam library Workshop content may be on a different drive from
    // the EXE. An exact native directory layout is required for these records.
    for (auto component = file.begin(); component != file.end(); ++component) {
        if (!same_path_part(*component, L"steamapps")) continue;
        auto next = std::next(component);
        for (const auto* expected : {L"workshop", L"content", L"287450"}) {
            if (next == file.end() || !same_path_part(*next, expected)) break;
            ++next;
            if (expected == std::wstring_view(L"287450") && next != file.end() && decimal_item(next->native()))
                return from_package(next, file.end(), RF_MOD_ORIGIN_WORKSHOP);
        }
    }
    return {};
}

ModObservation::ModObservation(fs::path game_root, std::size_t capacity)
    : game_root_(std::move(game_root)), capacity_(capacity), contexts_{{0, "unclassified", {}}} {
    if (capacity_ == 0) throw std::invalid_argument("Mod observation capacity must be positive");
}

bool ModObservation::bind_generated_rules(const fs::path& generated, const fs::path& fragment) {
    if (!generated.is_absolute()) return false;
    auto source = identify_observed_mod(game_root_, fragment);
    if (!source) return false;
    std::scoped_lock lock(mutex_);
    return generated_rules_.try_emplace(generated.lexically_normal(), std::move(*source)).second;
}

void ModObservation::forget_generated_rules(const fs::path& generated) {
    std::scoped_lock lock(mutex_);
    generated_rules_.erase(generated.lexically_normal());
}

RoNFixesModEventV1 ModObservation::push_event(const Context& context, RoNFixesModEventKind kind,
                                            RoNFixesModFileSource source, const ObservedFile* file) {
    RoNFixesModEventV1 event{};
    event.sequence = sequence_ + 1;
    event.context_instance = context.instance;
    event.kind = kind;
    event.source = source;
    copy_text(event.context, context.name);
    if (file) {
        event.origin = file->origin;
        copy_text(event.package, file->package);
        copy_text(event.file, file->file);
    }
    events_.push_back(event);
    sequence_ = event.sequence;
    if (events_.size() > capacity_) events_.pop_front();
    return event;
}

RoNFixesModEventV1 ModObservation::enter(std::string_view mode) {
    std::scoped_lock lock(mutex_);
    Context context{next_context_, std::string(mode), {}};
    contexts_.push_back(std::move(context));
    try {
        auto event = push_event(contexts_.back(), RF_MOD_CONTEXT_ENTERED);
        ++next_context_;
        return event;
    } catch (...) {
        contexts_.pop_back();
        throw;
    }
}

std::optional<RoNFixesModEventV1> ModObservation::leave() {
    std::scoped_lock lock(mutex_);
    if (contexts_.size() == 1) return {};
    // Restore the parent even if publishing this boundary cannot allocate.
    auto context = std::move(contexts_.back());
    contexts_.pop_back();
    return push_event(context, RF_MOD_CONTEXT_LEFT);
}

std::optional<RoNFixesModEventV1> ModObservation::file(const fs::path& path,
                                                       RoNFixesModFileSource method) {
    const auto key = path.lexically_normal();
    std::scoped_lock lock(mutex_);
    auto& context = contexts_.back();
    if (context.observed_files.contains(key)) return {};
    const auto generated = generated_rules_.find(key);
    std::optional<ObservedFile> package_file;
    const ObservedFile* source = nullptr;
    if (generated != generated_rules_.end()) {
        if (method != RF_MOD_XML_PARSED) return {};
        source = &generated->second;
        method = RF_MOD_ADDITIVE_RULES_PARSED;
    } else {
        package_file = identify_observed_mod(game_root_, path);
        if (!package_file) return {};
        source = &*package_file;
    }
    auto event = push_event(context, RF_MOD_FILE_OBSERVED, method, source);
    // More than this many distinct files still produce events, but cannot
    // make the deduplication index grow without bound.
    if (context.observed_files.size() < 16384)
        context.observed_files.emplace(key, ArtifactObservation{source->origin, method, source->package, source->file});
    return event;
}

RoNFixesModEventV1 ModObservation::artifact(RoNFixesModEventKind kind, const fs::path& path,
                                           ArtifactSidecarJob* sidecar) {
    const auto normal = path.lexically_normal();
    const auto root = game_root_.lexically_normal();
    const auto match = std::ranges::mismatch(root, normal, same_path_part);
    fs::path name;
    if (match.in1 == root.end()) {
        for (auto part = match.in2; part != normal.end(); ++part) name /= *part;
    } else {
        name = path.filename();
    }
    const ObservedFile file{RF_MOD_ORIGIN_NONE, {}, rf::utf8(name.generic_wstring())};
    std::scoped_lock lock(mutex_);
    const auto& context = contexts_.back();
    const auto event = push_event(context, kind, RF_MOD_SOURCE_NONE, &file);
    if (sidecar && (kind == RF_MOD_SAVE_WRITER_FINISHED || kind == RF_MOD_REPLAY_PROMOTED)) {
        sidecar->context = context.name;
        sidecar->observed.reserve(context.observed_files.size());
        for (const auto& entry : context.observed_files) sidecar->observed.push_back(entry.second);
    }
    return event;
}

RoNFixesModEventResult ModObservation::read(std::uint64_t after, RoNFixesModEventV1& event) const {
    std::scoped_lock lock(mutex_);
    if (events_.empty() || after >= sequence_) return RF_MOD_EVENT_EMPTY;
    if (after + 1 < events_.front().sequence) {
        event = events_.front();
        return RF_MOD_EVENT_GAP;
    }
    event = events_[static_cast<std::size_t>(after + 1 - events_.front().sequence)];
    return RF_MOD_EVENT_OK;
}

bool bind_observed_rules(const fs::path& generated, const fs::path& fragment) noexcept {
    LastErrorGuard guard;
    try {
        if (auto* state = recorder.load(std::memory_order_acquire))
            return state->bind_generated_rules(generated, fragment);
    } catch (...) { log_failure(); }
    return false;
}

void forget_observed_rules(const fs::path& generated) noexcept {
    LastErrorGuard guard;
    try {
        if (auto* state = recorder.load(std::memory_order_acquire))
            state->forget_generated_rules(generated);
    } catch (...) { log_failure(); }
}

void initialize_mod_observation(const fs::path& game_root) {
    // Native hooks remain live until process exit.
    auto observation = std::make_unique<ModObservation>(game_root);
    ModObservation* expected = nullptr;
    if (recorder.compare_exchange_strong(expected, observation.get(), std::memory_order_release))
        static_cast<void>(observation.release());
}

void abort_mod_observation() noexcept {
    delete recorder.exchange(nullptr, std::memory_order_acq_rel);
}

bool enter_observed_context(std::string_view mode) noexcept {
    LastErrorGuard guard;
    try {
        if (auto* state = recorder.load(std::memory_order_acquire)) {
            const auto event = state->enter(mode);
            try { log_event(event); }
            catch (...) { log_failure(); }
            return true;
        }
    } catch (...) { log_failure(); }
    return false;
}

void leave_observed_context() noexcept {
    LastErrorGuard guard;
    try {
        if (auto* state = recorder.load(std::memory_order_acquire))
            if (auto event = state->leave()) log_event(*event);
    } catch (...) { log_failure(); }
}

void observe_opened_file(std::wstring_view path, RoNFixesModFileSource source) noexcept {
    if (path.empty()) return;
    LastErrorGuard guard;
    try {
        if (auto* state = recorder.load(std::memory_order_acquire))
            if (auto event = state->file(fs::absolute(fs::path(path)), source)) log_event(*event);
    } catch (...) { log_failure(); }
}

void observe_artifact(RoNFixesModEventKind kind, std::wstring_view path,
                      const ArtifactFileRevision* opened_file,
                      std::optional<ArtifactGzipTrailer> gzip) noexcept {
    if (path.empty()) return;
    LastErrorGuard guard;
    try {
        if (auto* state = recorder.load(std::memory_order_acquire)) {
            const auto absolute = fs::absolute(fs::path(path)).lexically_normal();
            std::optional<ArtifactSidecarJob> sidecar;
            std::string_view unavailable;
            if (opened_file) {
                const auto revision = artifact_revision(absolute);
                const bool changed_by_game = kind == RF_MOD_SAVE_WRITER_FINISHED || kind == RF_MOD_REPLAY_PROMOTED;
                if (revision && (changed_by_game ? opened_file->same_file(*revision) : *opened_file == *revision))
                    sidecar.emplace(ArtifactSidecarJob{absolute, *revision, gzip, kind, {}, {}});
                else
                    unavailable = "path or revision unavailable";
            } else {
                unavailable = "native stream identity unavailable";
            }
            log_event(state->artifact(kind, absolute, sidecar ? &*sidecar : nullptr));
            if (sidecar) submit_artifact_sidecar(*sidecar);
            else if (artifact_outbox_enabled())
                runtime_event(std::format("MODARTIFACT sidecar skipped: {} kind={}", unavailable, static_cast<unsigned>(kind)));
        }
    } catch (...) { log_failure(); }
}

std::uint32_t read_mod_event(std::uint64_t after, RoNFixesModEventV1* event, std::uint32_t size) noexcept {
    if (!event || size != sizeof(*event)) return RF_MOD_EVENT_INVALID_ARGUMENT;
    try {
        if (auto* state = recorder.load(std::memory_order_acquire)) return state->read(after, *event);
    } catch (...) { log_failure(); }
    return RF_MOD_EVENT_UNAVAILABLE;
}
}
