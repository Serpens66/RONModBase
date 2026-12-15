#include "hooks/simulation_state.hpp"
#include "game/ee2024/replay_playback.hpp"
#include "core/platform.hpp"
#include "game/ee2024/object_lifetimes.hpp"
#include "game/ee2024/object_capacity.hpp"
#include "game/ee2024/selection_call.hpp"
#include "game/ee2024/simulation_work.hpp"
#include "game/ee2024/world_generation.hpp"
#include "hooks/preserve_thread_state.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace rf {
namespace {

std::atomic<SimulationStateDispatch*> dispatcher{};
thread_local const void* recovery_game{};
thread_local void* recovery_loader{};
thread_local std::optional<object_capacity::Layout> recovery_layout;
thread_local const void* failed_donor_save{};
thread_local const void* refused_source{};

// A recovery re-enters Game::run for a whole match. Consume the marker at its
// first startup load so that later saves loaded during that match remain regular.
template<class T>
class RecoveryScope {
    T& slot_;
    const T previous_;
public:
    RecoveryScope(T& slot, T value) noexcept : slot_(slot), previous_(std::exchange(slot, value)) {}
    ~RecoveryScope() { slot_ = previous_; }
};
constexpr std::array<std::uint8_t, 8> magic{'R', 'O', 'N', 'M', 'O', 'D', 'S', 1};
constexpr std::uint32_t plugin_limit = 1024 * 1024;
constexpr std::string_view lifetime_id = "!object_lifetimes";
constexpr std::uint32_t lifetime_version = 1;
constexpr std::string_view ground_id = "!world_ground";
constexpr std::uint32_t ground_version = 1;
constexpr std::size_t ground_record_limit = 9 + ground_id.size() + world_generation::ground_snapshot_limit;
constexpr std::size_t sha256_hex_size = 64;
constexpr std::size_t lifetime_record_limit = 9 + lifetime_id.size() + sha256_hex_size +
    object_lifetimes::State::maximum_snapshot_size();

void append_u32(std::vector<std::uint8_t>& output, std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) output.push_back(static_cast<std::uint8_t>(value >> shift));
}

std::uint32_t read_u32(const std::uint8_t* bytes) noexcept {
    return bytes[0] | (std::uint32_t(bytes[1]) << 8) | (std::uint32_t(bytes[2]) << 16) | (std::uint32_t(bytes[3]) << 24);
}

struct Stream {
    std::uintptr_t base;
    void* file;

    int tell() const {
        using Native = int(__thiscall*)(void*);
        return reinterpret_cast<Native>(base + 0x63a5a0)(file);
    }
    bool seek(int position) const {
        using Native = int(__thiscall*)(void*, int, int);
        const auto result = reinterpret_cast<Native>(base + 0x63a560)(file, position, 0);
        const auto gzip = *static_cast<const void* const*>(file);
        return result == (gzip ? position : 0) && tell() == position;
    }
    int read(std::span<std::uint8_t> bytes) const {
        using Native = int(__thiscall*)(void*, void*, int);
        return reinterpret_cast<Native>(base + 0x63a650)(file, bytes.data(), static_cast<int>(bytes.size()));
    }
    bool write(std::span<const std::uint8_t> bytes) const {
        using Native = int(__thiscall*)(void*, const void*, int);
        const auto count = static_cast<int>(bytes.size());
        return reinterpret_cast<Native>(base + 0x63a610)(file, bytes.data(), count) == count;
    }
};

int __fastcall save_recovery_donor(void* save, void*, const void* filename, int overwrite) {
    const auto base = dispatcher.load(std::memory_order_acquire)->image();
    if (const auto* owner = object_capacity::FreshInitialization::for_image(base)) {
        const auto* game = simulation_work::live_game(base);
        if (!owner->matches_active_layout(game)) {
            // Feed the existing recovery failure path. SyncFile will decline opening this filename.
            failed_donor_save = filename;
            const PreserveThreadState preserve;
            runtime_event("Object capacity recovery save declined: live tables differ from the committed layout");
            return 1;
        }
    }
    using Save = int(__thiscall*)(void*, const void*, int);
    const auto status = reinterpret_cast<Save>(base + 0x1a8220)(save, filename, overwrite);
    failed_donor_save = status ? filename : nullptr;
    return status;
}

int __fastcall send_recovery_save(void* transfer, void*, const void* filename, int option, int flags, void* peers) {
    const auto base = dispatcher.load(std::memory_order_acquire)->image();
    const auto* failed = std::exchange(failed_donor_save, nullptr);
    const RecoveryScope<const void*> sending{refused_source, failed == filename ? failed : nullptr};
    using Send = int(__thiscall*)(void*, const void*, int, int, void*);
    return reinterpret_cast<Send>(base + 0x5396e0)(transfer, filename, option, flags, peers);
}

int __fastcall open_transfer_source(void* file, void*, const void* filename, int mode) {
    // Let SyncFile send its native failure packet and run its usual cleanup.
    if (refused_source && refused_source == filename && mode == 0) {
        refused_source = nullptr;
        return 1; // LIBERR_GENERAL
    }
    const auto base = dispatcher.load(std::memory_order_acquire)->image();
    using Open = int(__thiscall*)(void*, const void*, int);
    return reinterpret_cast<Open>(base + 0x62dcd0)(file, filename, mode);
}

void __fastcall run_recovery_game(void* game, void*) {
    const auto base = dispatcher.load(std::memory_order_acquire)->image();
    const RecoveryScope<const void*> recovery{recovery_game, game};
    const auto* owner = object_capacity::FreshInitialization::for_image(base);
    // The native recovery caller has closed the lists. Capture the old layout before
    // Game::run preinitializes the world using the stock limits for the incoming save.
    const auto previous = owner ? owner->active_layout() : std::nullopt;
    const RecoveryScope<std::optional<object_capacity::Layout>> limits{recovery_layout, previous};
    reinterpret_cast<void(__thiscall*)(void*)>(base + 0x184590)(game);
}

int __fastcall load_game_at_start(void* loader, void*, const void* filename) {
    const auto base = dispatcher.load(std::memory_order_acquire)->image();
    const auto* pending = std::exchange(recovery_game, nullptr);
    if (pending && simulation_work::live_game(base) != pending) return 6;
    const RecoveryScope<void*> recovery{recovery_loader, pending ? loader : nullptr};
    return reinterpret_cast<int(__thiscall*)(void*, const void*)>(base + 0x1a72f0)(loader, filename);
}

int __fastcall save_hook(void* save, void*, void* stream) noexcept {
    const auto* current = dispatcher.load(std::memory_order_acquire);
    return current->save(save, stream, current->image());
}

int __fastcall load_hook(void* load, void*, void* stream) noexcept {
    const auto* current = dispatcher.load(std::memory_order_acquire);
    auto kind = SimulationStateDispatch::LoadKind::regular;
    if (recovery_loader && recovery_loader == load) {
        recovery_loader = nullptr;
        kind = SimulationStateDispatch::LoadKind::recovery;
    }
    return current->load(load, stream, current->image(), kind);
}

void close_hook(safetyhook::Context& context) noexcept {
    const auto current = dispatcher.load(std::memory_order_acquire);
    if (!current) return;
    const PreserveThreadState preserve;
    if (context.ecx == *reinterpret_cast<const std::uintptr_t*>(current->image() + 0x806188)) current->reset(true);
}

void checksum_hook(safetyhook::Context& context) noexcept {
    const auto current = dispatcher.load(std::memory_order_acquire);
    if (!current) return;
    const PreserveThreadState preserve;
    const auto digest = current->checksum();
    if (!digest) return;
    // The displaced ADD combines ESI with the script subtotal in EAX. Leave
    // that subtotal intact so the adjacent RoNFixes RNG mixer still composes.
    context.esi += digest;
    if (context.eax + context.esi == 0) ++context.esi;
}
}

SimulationStateDispatch::~SimulationStateDispatch() {
    if (attached_) dispatcher.store(nullptr, std::memory_order_release);
}

void SimulationStateDispatch::attach(std::uintptr_t image) {
    image_ = image;
    SimulationStateDispatch* previous{};
    if (!dispatcher.compare_exchange_strong(previous, this, std::memory_order_release))
        throw std::logic_error("Simulation state dispatcher is already in use");
    attached_ = true;
}

void SimulationStateDispatch::subscribe(std::string_view owner, const RONModBaseSimulationStateV1& state,
                                        CheckpointRequirement requirement) {
    if (attached_ || owner.empty() || owner.size() > 63 || owner.starts_with('!') ||
        std::ranges::find(subscribers_, owner, &Subscriber::owner) != subscribers_.end())
        throw std::invalid_argument("Invalid or duplicate simulation state provider");
    const auto total = std::accumulate(subscribers_.begin(), subscribers_.end(), 9 + owner.size() + state.length,
        [](std::size_t sum, const Subscriber& subscriber) {
            return sum + 9 + subscriber.owner.size() + subscriber.state.length;
        });
    if (total > plugin_limit) throw std::length_error("Simulation state exceeds the save block limit");
    subscribers_.push_back({std::string(owner), state, requirement});
}

void SimulationStateDispatch::enable_object_lifetimes(object_lifetimes::State& state,
                                                      LifetimeCheckpoints checkpoints) {
    if (attached_ || object_lifetimes_)
        throw std::logic_error("Object lifetime state is already configured or attached");
    object_lifetimes_ = &state;
    lifetime_checkpoints_ = checkpoints;
}

void SimulationStateDispatch::remove_last() noexcept { subscribers_.pop_back(); }

std::vector<HookRequest> SimulationStateDispatch::plans(std::uintptr_t base) {
    constexpr std::uint32_t load_site = 0x1a7595;
    std::vector<std::uint8_t> replacement{0xe8, 0, 0, 0, 0};
    const auto rel32 = reinterpret_cast<std::uintptr_t>(load_hook) - (base + load_site + replacement.size());
    std::memcpy(replacement.data() + 1, &rel32, sizeof(rel32));
    return {
        {"write_simulation_state", 0x1a81f0, {0x55, 0x8b, 0xec, 0x8b, 0x45, 0x08}, HookKind::inline_hook,
         reinterpret_cast<void*>(save_hook), &original_save_, "simulation_state", "ronmodbase"},
        {"read_simulation_state", load_site, {0xe8, 0x96, 0xf8, 0xff, 0xff}, HookKind::bytes, nullptr, nullptr,
         "simulation_state", "ronmodbase", std::move(replacement)},
        {"reset_simulation_state", 0x2b7b50, {0x55, 0x8b, 0xec, 0x51, 0x53}, HookKind::mid_hook,
         reinterpret_cast<void*>(close_hook), nullptr, "simulation_state", "ronmodbase"},
        {"checksum_simulation_state", 0x5409ed, {0x89, 0x45, 0xc9, 0x03, 0xc6}, HookKind::mid_hook,
         reinterpret_cast<void*>(checksum_hook), nullptr, "simulation_state", "ronmodbase"},
    };
}

std::array<HookRequest, 5> SimulationStateDispatch::recovery_plans(std::uintptr_t base) {
    return {{
        {"mark_recovery_game", 0x186e56, {0xe8, 0x35, 0xd7, 0xff, 0xff}, HookKind::bytes, nullptr, nullptr,
         "simulation_recovery_state", "ronmodbase", selection_call::bytes(base + 0x186e56,
             reinterpret_cast<std::uintptr_t>(run_recovery_game))},
        {"mark_recovery_load", 0x184ba6, {0xe8, 0x45, 0x27, 0x02, 0x00}, HookKind::bytes, nullptr, nullptr,
         "simulation_recovery_state", "ronmodbase", selection_call::bytes(base + 0x184ba6,
             reinterpret_cast<std::uintptr_t>(load_game_at_start))},
        {"observe_recovery_donor_save", 0x53ecbf, {0xe8, 0x5c, 0x95, 0xc6, 0xff}, HookKind::bytes, nullptr, nullptr,
         "simulation_recovery_state", "ronmodbase", selection_call::bytes(base + 0x53ecbf,
             reinterpret_cast<std::uintptr_t>(save_recovery_donor))},
        {"guard_recovery_donor_send", 0x53ecd9, {0xe8, 0x02, 0xaa, 0xff, 0xff}, HookKind::bytes, nullptr, nullptr,
         "simulation_recovery_state", "ronmodbase", selection_call::bytes(base + 0x53ecd9,
             reinterpret_cast<std::uintptr_t>(send_recovery_save))},
        {"refuse_failed_recovery_source", 0x53976f, {0xe8, 0x5c, 0x45, 0x0f, 0x00}, HookKind::bytes, nullptr, nullptr,
         "simulation_recovery_state", "ronmodbase", selection_call::bytes(base + 0x53976f,
             reinterpret_cast<std::uintptr_t>(open_transfer_source))},
    }};
}

std::vector<std::uint8_t> SimulationStateDispatch::encode_plugins() const {
    std::vector<const Subscriber*> ordered;
    for (const auto& subscriber : subscribers_) ordered.push_back(&subscriber);
    std::ranges::sort(ordered, {}, [](const Subscriber* subscriber) -> const std::string& { return subscriber->owner; });
    std::vector<std::uint8_t> payload;
    for (const auto* subscriber : ordered) {
        const auto& state = subscriber->state;
        const auto& owner = subscriber->owner;
        if (payload.size() + 9 + owner.size() + state.length > plugin_limit)
            throw std::runtime_error("Simulation state is too large to save");
        payload.push_back(static_cast<std::uint8_t>(owner.size()));
        payload.insert(payload.end(), owner.begin(), owner.end());
        append_u32(payload, state.version);
        append_u32(payload, state.length);
        const auto offset = payload.size();
        payload.resize(offset + state.length);
        if (!state.write(payload.data() + offset, state.length))
            throw std::runtime_error("Simulation state provider failed to save");
    }
    return payload;
}

std::vector<std::uint8_t> SimulationStateDispatch::encode() const {
    auto plugin_data = encode_plugins();
    std::vector<std::uint8_t> payload;
    const auto append_header = [&](std::string_view id, std::uint32_t version, std::size_t length) {
        payload.push_back(static_cast<std::uint8_t>(id.size()));
        payload.insert(payload.end(), id.begin(), id.end());
        append_u32(payload, version);
        append_u32(payload, static_cast<std::uint32_t>(length));
    };
    if (object_lifetimes_) {
        const auto snapshot_length = object_lifetimes_->snapshot_size();
        if (snapshot_length) {
            append_header(lifetime_id, lifetime_version, sha256_hex_size + snapshot_length);
            const auto digest_offset = payload.size();
            const auto snapshot_offset = digest_offset + sha256_hex_size;
            payload.resize(snapshot_offset + snapshot_length);
            const auto snapshot = std::span{payload}.subspan(snapshot_offset);
            if (object_lifetimes_->write_snapshot(snapshot) != snapshot_length)
                throw std::runtime_error("Object lifetime state changed while saving");
            std::ranges::copy(sha256(snapshot), payload.data() + digest_offset);
        } else if (lifetime_checkpoints_ == LifetimeCheckpoints::required) {
            throw std::runtime_error("Object lifetime state is unavailable for this save");
        }
    }
    if (ground_image_) {
        const auto ground = world_generation::save_ground(ground_image_);
        if (!ground.empty()) {
            append_header(ground_id, ground_version, ground.size());
            payload.insert(payload.end(), ground.begin(), ground.end());
        }
    }
    if (payload.empty()) return plugin_data;
    payload.insert(payload.end(), plugin_data.begin(), plugin_data.end());
    return payload;
}

bool SimulationStateDispatch::decode(std::span<const std::uint8_t> payload, LoadKind kind) const {
    if (payload.size() > plugin_limit + (object_lifetimes_ ? lifetime_record_limit : 0) +
            (ground_image_ ? ground_record_limit : 0)) return false;
    std::vector<std::span<const std::uint8_t>> values(subscribers_.size());
    std::span<const std::uint8_t> lifetime_snapshot, ground_snapshot;
    std::size_t plugin_bytes = 0;
    std::string_view previous;
    while (!payload.empty()) {
        const auto id_length = payload.front();
        payload = payload.subspan(1);
        if (!id_length || id_length > 63 || payload.size() < id_length + 8u) return false;
        const std::string_view id(reinterpret_cast<const char*>(payload.data()), id_length);
        if (id <= previous) return false;
        previous = id;
        payload = payload.subspan(id_length);
        const auto version = read_u32(payload.data());
        const auto length = read_u32(payload.data() + 4);
        payload = payload.subspan(8);
        if (!version || !length || payload.size() < length) return false;
        if (id == ground_id) {
            if (!ground_image_ || version != ground_version || length > world_generation::ground_snapshot_limit)
                return false;
            ground_snapshot = payload.first(length);
            payload = payload.subspan(length);
            continue;
        }
        if (id.starts_with('!')) {
            if (!object_lifetimes_ || id != lifetime_id || version != lifetime_version ||
                length <= sha256_hex_size || length > sha256_hex_size + object_lifetimes::State::maximum_snapshot_size())
                return false;
            const std::string_view digest(reinterpret_cast<const char*>(payload.data()), sha256_hex_size);
            lifetime_snapshot = payload.first(length).subspan(sha256_hex_size);
            if (sha256(lifetime_snapshot) != digest) return false;
            payload = payload.subspan(length);
            continue;
        }
        plugin_bytes += 9 + id_length + length;
        if (length > 65536 || plugin_bytes > plugin_limit) return false;
        for (std::size_t i = 0; i < subscribers_.size(); ++i) {
            const auto& subscriber = subscribers_[i];
            if (subscriber.owner != id) continue;
            if (version != subscriber.state.version || length != subscriber.state.length ||
                !subscriber.state.validate(payload.data(), length)) return false;
            values[i] = payload.first(length);
            break;
        }
        payload = payload.subspan(length);
    }

    if (kind == LoadKind::recovery) {
        for (std::size_t i = 0; i < subscribers_.size(); ++i) {
            if (values[i].empty() && subscribers_[i].requirement == CheckpointRequirement::required_for_recovery)
                return false;
        }
    }
    if (object_lifetimes_) {
        if (!lifetime_snapshot.empty()) {
            if (!object_lifetimes_->restore_snapshot(lifetime_snapshot)) return false;
        } else {
            if (lifetime_checkpoints_ == LifetimeCheckpoints::required) return false;
            object_lifetimes_->invalidate();
        }
    }
    if (ground_image_) {
        if (ground_snapshot.empty()) world_generation::clear_ground();
        else if (!world_generation::restore_ground(ground_image_, ground_snapshot)) return false;
    }
    for (std::size_t i = 0; i < subscribers_.size(); ++i)
        subscribers_[i].state.restore(values[i].data(), static_cast<std::uint32_t>(values[i].size()));
    return true;
}

std::uint32_t SimulationStateDispatch::checksum() const noexcept {
    try {
        const auto payload = encode_plugins();
        const auto lifetimes = object_lifetimes_ ? object_lifetimes_->checksum() : 0;
        const bool include_lifetimes = lifetimes || lifetime_checkpoints_ == LifetimeCheckpoints::required;
        const auto ground = ground_image_ ? world_generation::ground_checksum(ground_image_) : 0;
        if (payload.empty() && !include_lifetimes && !ground) return 0;
        std::uint32_t hash = 2166136261u;
        for (const auto byte : payload) hash = (hash ^ byte) * 16777619u;
        if (include_lifetimes) {
            for (unsigned shift = 0; shift < 32; shift += 8)
                hash = (hash ^ static_cast<std::uint8_t>(lifetimes >> shift)) * 16777619u;
        }
        if (ground) {
            for (const auto byte : ground_id) hash = (hash ^ static_cast<std::uint8_t>(byte)) * 16777619u;
            for (unsigned shift = 0; shift < 32; shift += 8)
                hash = (hash ^ static_cast<std::uint8_t>(ground >> shift)) * 16777619u;
        }
        return hash ? hash : 1;
    } catch (...) {
        runtime_event("simulation_state: could not hash state for multiplayer");
        return 0;
    }
}

void SimulationStateDispatch::reset(bool native_world_close) const noexcept {
    if (ground_image_) world_generation::clear_ground();
    if (object_lifetimes_) {
        if (native_world_close)
            object_lifetimes_->close_world();
        else
            object_lifetimes_->invalidate();
    }
    for (const auto& subscriber : subscribers_) {
        try { subscriber.state.restore(nullptr, 0); }
        catch (...) { runtime_event("simulation_state: plugin reset failed"); }
    }
}

int SimulationStateDispatch::save(void* native_save, void* stream, std::uintptr_t base) const noexcept {
    using NativeSave = int(__thiscall*)(void*, void*);
    const auto status = reinterpret_cast<NativeSave>(original_save_)(native_save, stream);
    if (status) return status;
    const PreserveThreadState preserve;
    try {
        const auto payload = encode();
        if (payload.empty()) return 0;
        std::vector<std::uint8_t> header(magic.begin(), magic.end());
        append_u32(header, static_cast<std::uint32_t>(payload.size()));
        const Stream output{base, stream};
        if (output.write(header) && output.write(payload)) return 0;
    } catch (...) {}
    runtime_event("simulation_state: could not write save state");
    return 1;
}

object_capacity::SaveLayoutProbe SimulationStateDispatch::probe_object_layout(void* stream, std::uintptr_t base) noexcept {
    using namespace object_capacity;
    if (!stream || !base) return {SaveLayoutStatus::stream_error};
    const PreserveThreadState preserve;
    Stream input{base, stream};
    const auto start = input.tell();
    constexpr int version_size = 4;
    if (start < version_size) return {SaveLayoutStatus::stream_error};

    std::array<std::uint8_t, version_size> version{};
    SaveLayoutProbe result{SaveLayoutStatus::stream_error};
    if (input.seek(start - version_size) && input.read(version) == version_size) {
        const SavePrefixReader reader{&input,
            [](void* context, std::span<std::uint8_t> bytes) noexcept {
                return static_cast<Stream*>(context)->read(bytes) == static_cast<int>(bytes.size());
            },
            [](void* context, std::size_t count) noexcept {
                const auto& input = *static_cast<Stream*>(context);
                const auto cursor = input.tell();
                return cursor >= 0 && count <= static_cast<std::size_t>(std::numeric_limits<int>::max() - cursor) &&
                    input.seek(cursor + static_cast<int>(count));
            }};
        result = read_save_layout(read_u32(version.data()), reader);
    }
    if (input.tell() != start && !input.seek(start)) return {SaveLayoutStatus::stream_error};
    return result;
}

int SimulationStateDispatch::load(void* native_load, void* stream, std::uintptr_t base, LoadKind kind) const noexcept {
    const simulation_work::Suspension load_excluded;
    object_capacity::LoadTransition capacity;
    if (auto* owner = object_capacity::FreshInitialization::for_image(base)) {
        const auto probe = probe_object_layout(stream, base);
        std::optional<object_capacity::Layout> recorded;
        if (kind == LoadKind::recovery) {
            if (!recovery_layout || probe.status != object_capacity::SaveLayoutStatus::ready ||
                probe.layout != *recovery_layout) {
                runtime_event("Object capacity recovery declined: the donor layout differs from the interrupted match");
                reset();
                return 6;
            }
            recorded = recovery_layout;
        } else if (replay_playback::is_playback_stream(base, stream)) {
            recorded = replay_playback::object_layout_for_load(base, stream).value_or(probe.layout);
        }
        if (!capacity.begin(*owner, native_load, probe, recorded)) {
            runtime_event("Object capacity load declined before replacing the current world");
            if (kind == LoadKind::recovery) reset();
            return 6;
        }
    }
    // Native reconstruction can enter network callbacks. The previous world's tokens
    // must be unusable from the start of the operation, including on native error.
    if (object_lifetimes_) object_lifetimes_->invalidate();
    if (ground_image_) world_generation::clear_ground();
    using NativeLoad = int(__thiscall*)(void*, void*);
    const auto status = reinterpret_cast<NativeLoad>(base + 0x1a6e30)(native_load, stream);
    if (status || !capacity.completed()) {
        if (kind == LoadKind::recovery) reset();
        return status ? status : 6;
    }
    const PreserveThreadState preserve;
    try {
        const Stream input{base, stream};
        const auto start = input.tell();
        std::array<std::uint8_t, magic.size()> marker{};
        const auto count = start < 0 ? -1 : input.read(marker);
        if (count >= 0 && count <= static_cast<int>(marker.size())) {
            if (count != static_cast<int>(marker.size()) || marker != magic) {
                // A short matching prefix or a recognized family with an unknown
                // version belongs to the extension, even in legacy-compatible mode.
                const auto prefix_length = std::min(static_cast<std::size_t>(count), magic.size() - 1);
                const bool recognized_marker = prefix_length &&
                    std::equal(marker.begin(), marker.begin() + prefix_length, magic.begin());
                const bool requires_checkpoint = lifetime_checkpoints_ == LifetimeCheckpoints::required ||
                    (kind == LoadKind::recovery && std::ranges::any_of(subscribers_, [](const auto& subscriber) {
                        return subscriber.requirement == CheckpointRequirement::required_for_recovery;
                    }));
                if (!requires_checkpoint && !recognized_marker && input.seek(start)) {
                    reset();
                    return 0;
                }
            } else {
                std::array<std::uint8_t, 4> size{};
                if (input.read(size) == static_cast<int>(size.size())) {
                    const auto length = read_u32(size.data());
                    if (length && length <= plugin_limit + (object_lifetimes_ ? lifetime_record_limit : 0) +
                            (ground_image_ ? ground_record_limit : 0)) {
                        std::vector<std::uint8_t> payload(length);
                        if (input.read(payload) == static_cast<int>(length) && decode(payload, kind)) return 0;
                    }
                }
            }
        }
    } catch (...) {}
    reset();
    runtime_event("simulation_state: invalid or incompatible save state");
    return 1;
}

}
