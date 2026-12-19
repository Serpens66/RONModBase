#pragma once

#include "hooks/manager.hpp"
#include <RoNFixes/simulation.h>

#include <array>

namespace rf {

namespace object_lifetimes { class State; }
namespace object_capacity { struct SaveLayoutProbe; }
namespace automatic_script_session { class Session; }

class SimulationStateDispatch {
public:
    enum class LifetimeCheckpoints { optional, required };
    enum class CheckpointRequirement { optional, required_for_recovery };
    enum class LoadKind { regular, recovery };

private:
    struct Subscriber {
        std::string owner;
        RONModBaseSimulationStateV1 state;
        CheckpointRequirement requirement;
    };
    std::vector<Subscriber> subscribers_;
    object_lifetimes::State* object_lifetimes_{};
    automatic_script_session::Session* bhs_{};
    LifetimeCheckpoints lifetime_checkpoints_{LifetimeCheckpoints::optional};
    std::uintptr_t ground_image_{};
    std::uintptr_t image_{};
    bool attached_{};
    bool native_requirements_{};
    bool native_features_available_{};
    bool additive_content_{};
    std::vector<std::string> native_features_;
    void* original_save_{};
    [[nodiscard]] std::vector<std::uint8_t> encode_plugins() const;
public:
    ~SimulationStateDispatch();
    void attach(std::uintptr_t image);
    [[nodiscard]] std::uintptr_t image() const noexcept { return image_; }
    void subscribe(std::string_view owner, const RONModBaseSimulationStateV1& state,
                   CheckpointRequirement requirement = CheckpointRequirement::optional);
    // Legacy loads may leave the tracker inactive. A present block must always validate.
    void enable_object_lifetimes(object_lifetimes::State& state, LifetimeCheckpoints checkpoints);
    void enable_ground_checkpoint(std::uintptr_t image) noexcept { ground_image_ = image; }
    void enable_bhs_checkpoint(automatic_script_session::Session& session) noexcept { bhs_ = &session; }
    void remove_last() noexcept;
    void enable_native_requirements() noexcept { native_requirements_ = true; }
    void bind_native_features(std::vector<std::string> accepted, bool additive) { native_features_ = std::move(accepted); additive_content_ = additive; native_features_available_ = true; }
    std::vector<HookRequest> plans(std::uintptr_t base);
    // Install with the shared save and load plan before using recovery-only requirements.
    static std::array<HookRequest, 5> recovery_plans(std::uintptr_t base);
    static std::vector<HookRequest> world_load_plans(std::uintptr_t base, bool include_shared_result = true);
    static std::array<HookRequest, 3> save_stream_integrity_plans();
    static std::array<HookRequest, 2> ground_overlay_plans();
    static void observe_loading_coast(std::uintptr_t base, std::uintptr_t world, int x, int y) noexcept;
    static bool reject_saved_world(safetyhook::Context& context) noexcept;
    [[nodiscard]] std::vector<std::uint8_t> encode() const;
    bool decode(std::span<const std::uint8_t> payload, LoadKind kind = LoadKind::regular) const;
    std::uint32_t checksum() const noexcept;
    void reset(bool native_world_close = false) const noexcept;
    int save(void* native_save, void* stream, std::uintptr_t base) const noexcept;
    // Inspect an open native save stream without loading a world. Restores its input cursor.
    static object_capacity::SaveLayoutProbe probe_object_layout(void* stream, std::uintptr_t base) noexcept;
    // Verify native gzip before loading a wide layout. The caller must discard an input that fails validation.
    static bool verify_capacity_save_stream(void* stream, std::uintptr_t base) noexcept;
    static bool read_saved_bytes(void* stream, std::uintptr_t base, std::span<std::uint8_t> bytes) noexcept;
    static bool verify_saved_object_list(void* stream, std::uintptr_t base, std::uint32_t slot_limit) noexcept;
    int load(void* native_load, void* stream, std::uintptr_t base,
             LoadKind kind = LoadKind::regular) const noexcept;
};

}
