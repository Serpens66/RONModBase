#include "hooks/simulation_state.hpp"
#include "core/platform.hpp"
#include "hooks/preserve_thread_state.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <numeric>
#include <stdexcept>

namespace rf {
namespace {

std::atomic<SimulationStateDispatch*> dispatcher{};
constexpr std::array<std::uint8_t, 8> magic{'R', 'O', 'N', 'M', 'O', 'D', 'S', 1};
constexpr std::uint32_t payload_limit = 1024 * 1024;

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

int __fastcall save_hook(void* save, void*, void* stream) noexcept {
    return dispatcher.load(std::memory_order_acquire)->save(save, stream,
        reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
}

int __fastcall load_hook(void* load, void*, void* stream) noexcept {
    return dispatcher.load(std::memory_order_acquire)->load(load, stream,
        reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
}

void close_hook(safetyhook::Context& context) noexcept {
    const auto current = dispatcher.load(std::memory_order_acquire);
    if (!current) return;
    const PreserveThreadState preserve;
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    if (context.ecx == *reinterpret_cast<const std::uintptr_t*>(base + 0x806188)) current->reset();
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

void SimulationStateDispatch::attach() {
    SimulationStateDispatch* previous{};
    if (!dispatcher.compare_exchange_strong(previous, this, std::memory_order_release))
        throw std::logic_error("Simulation state dispatcher is already in use");
    attached_ = true;
}

void SimulationStateDispatch::subscribe(std::string_view owner, const RONModBaseSimulationStateV1& state) {
    if (attached_ || owner.empty() || owner.size() > 63)
        throw std::invalid_argument("Invalid simulation state provider");
    const auto total = std::accumulate(subscribers_.begin(), subscribers_.end(), 9 + owner.size() + state.length,
        [](std::size_t sum, const Subscriber& subscriber) {
            return sum + 9 + subscriber.owner.size() + subscriber.state.length;
        });
    if (total > payload_limit) throw std::length_error("Simulation state exceeds the save block limit");
    subscribers_.push_back({std::string(owner), state});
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

std::vector<std::uint8_t> SimulationStateDispatch::encode() const {
    std::vector<const Subscriber*> ordered;
    for (const auto& subscriber : subscribers_) ordered.push_back(&subscriber);
    std::ranges::sort(ordered, {}, [](const Subscriber* subscriber) -> const std::string& { return subscriber->owner; });
    std::vector<std::uint8_t> payload;
    for (const auto* subscriber : ordered) {
        const auto& state = subscriber->state;
        const auto& owner = subscriber->owner;
        if (payload.size() + 9 + owner.size() + state.length > payload_limit)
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

bool SimulationStateDispatch::decode(std::span<const std::uint8_t> payload) const {
    if (payload.size() > payload_limit) return false;
    std::vector<std::span<const std::uint8_t>> values(subscribers_.size());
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
        if (!version || !length || length > 65536 || payload.size() < length) return false;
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

    for (std::size_t i = 0; i < subscribers_.size(); ++i)
        subscribers_[i].state.restore(values[i].data(), static_cast<std::uint32_t>(values[i].size()));
    return true;
}

std::uint32_t SimulationStateDispatch::checksum() const noexcept {
    try {
        const auto payload = encode();
        if (payload.empty()) return 0;
        std::uint32_t hash = 2166136261u;
        for (const auto byte : payload) hash = (hash ^ byte) * 16777619u;
        return hash ? hash : 1;
    } catch (...) {
        runtime_event("simulation_state: could not hash state for multiplayer");
        return 0;
    }
}

void SimulationStateDispatch::reset() const noexcept {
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

int SimulationStateDispatch::load(void* native_load, void* stream, std::uintptr_t base) const noexcept {
    using NativeLoad = int(__thiscall*)(void*, void*);
    const auto status = reinterpret_cast<NativeLoad>(base + 0x1a6e30)(native_load, stream);
    if (status) return status;
    const PreserveThreadState preserve;
    try {
        const Stream input{base, stream};
        const auto start = input.tell();
        std::array<std::uint8_t, magic.size()> marker{};
        const auto count = start < 0 ? -1 : input.read(marker);
        if (count >= 0 && count <= static_cast<int>(marker.size())) {
            if (count != static_cast<int>(marker.size()) || marker != magic) {
                const bool truncated_marker = count > 0 && count < static_cast<int>(marker.size()) &&
                    std::equal(marker.begin(), marker.begin() + count, magic.begin());
                if (!truncated_marker && input.seek(start)) {
                    reset();
                    return 0;
                }
            } else {
                std::array<std::uint8_t, 4> size{};
                if (input.read(size) == static_cast<int>(size.size())) {
                    const auto length = read_u32(size.data());
                    if (length && length <= payload_limit) {
                        std::vector<std::uint8_t> payload(length);
                        if (input.read(payload) == static_cast<int>(length) && decode(payload)) return 0;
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
