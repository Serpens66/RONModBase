#pragma once

#include "hooks/manager.hpp"
#include "game/ee2024/replay_header.hpp"

#include <array>
#include <atomic>
#include <mutex>
#include <optional>
#include <utility>

namespace rf::object_capacity {

struct Layout {
    int units{2000};
    int buildings{1000};

    bool operator==(const Layout&) const noexcept = default;
    constexpr int total() const noexcept { return units + buildings; }
    constexpr bool valid() const noexcept {
        return units >= 2000 && units <= 31000 && buildings >= 1000 && buildings <= 32000 - units;
    }
};

// Selects only the owned instruction set. The caller must coordinate live list storage and world state.
std::vector<HookRequest> operand_plan(Layout from, Layout to);
HookRequest scenario_export_plan(std::uintptr_t base);

// Read on the game thread after native object initialization or reconstruction.
// A partial transition, stale game, or disagreement with the allocators has no layout.
std::optional<Layout> read_live_layout(std::uintptr_t base, const void* game) noexcept;

enum class SaveLayoutStatus { ready, unsupported_version, malformed, inconsistent_total, stream_error, unsupported_mode };
struct SaveLayoutProbe {
    SaveLayoutStatus status{SaveLayoutStatus::malformed};
    Layout layout{};
    std::uint32_t declared_total{};
    std::array<replay_header::Selection,2> selections{};
    bool legacy_game_info{};
};

struct SavePrefixReader {
    void* context{};
    bool (*read)(void*, std::span<std::uint8_t>) noexcept{};
    bool (*skip)(void*, std::size_t) noexcept{};
};

// The reader starts immediately after the native save version, before the first GameInfo.
SaveLayoutProbe read_save_layout(std::uint32_t version, SavePrefixReader reader) noexcept;

// Delimits the native Game::init call made by Game::run. A saved-game preinit must remain stock.
class WorldInitScope {
public:
    WorldInitScope(const void* game, bool fresh, bool allows_expansion = true) noexcept;
    ~WorldInitScope();
    WorldInitScope(const WorldInitScope&) = delete;
    WorldInitScope& operator=(const WorldInitScope&) = delete;

private:
    const void* previous_game_{};
    bool previous_fresh_{};
    bool previous_allows_expansion_{};
};

// The caller that attaches this adapter must hold the image and guarantee quiescence at world initialization.
class FreshInitialization {
public:
    FreshInitialization() = default;
    ~FreshInitialization();
    FreshInitialization(const FreshInitialization&) = delete;
    FreshInitialization& operator=(const FreshInitialization&) = delete;

    static std::vector<HookRequest> plans(std::uintptr_t base, bool include_shared_load_result = true);
    static FreshInitialization* for_image(std::uintptr_t base) noexcept;
    bool attach(std::uintptr_t base, HookManager& manager, std::string_view module, Layout configured) noexcept;
    int initialize(void* objects) noexcept;
    void finish_fresh_initialization(const void* game, bool succeeded) noexcept;
    // The last committed layout remains available after the native lists have closed.
    std::optional<Layout> active_layout() const noexcept;
    std::optional<Layout> live_layout(const void* game) const noexcept;
    bool matches_active_layout(const void* game) const noexcept;
    int export_scenario_with_stock_layout(void* writer, const void* path, const void* context, void* chunks);

private:
    friend class LoadTransition;
    class MutationGate {
    public:
        bool try_lock() noexcept { return !locked_.test_and_set(std::memory_order_acquire); }
        void unlock() noexcept { locked_.clear(std::memory_order_release); }

    private:
        std::atomic_flag locked_{};
    };
    mutable MutationGate mutation_gate_;
    bool prepare_layout(Layout target);
    std::uintptr_t base_{};
    HookManager* manager_{};
    std::string_view module_{};
    Layout configured_{};
    Layout active_{};
    const void* published_game_{};
};

// Stage game-heap allocations before changing any descriptor. The caller must keep
// the world quiescent and coordinate the operand group with this transaction.
class ListStorage {
public:
    ListStorage() = default;
    ListStorage(const ListStorage&) = delete;
    ListStorage& operator=(const ListStorage&) = delete;
    ~ListStorage();

    bool prepare_fresh(std::uintptr_t base, Layout target) noexcept;
    bool prepare_loaded(std::uintptr_t base, Layout saved, Layout target) noexcept;
    bool commit() noexcept;

private:
    friend class LoadStorage;
    struct List {
        void** table{};
        int length{};
        int capacity{};
        int unit_mark{};
        int building_mark{};
        int wall_mark{};
        bool operator==(const List&) const noexcept = default;
    };

    using Allocate = void* (__cdecl *)(std::size_t);
    using Release = void (__cdecl *)(void*);
    std::array<List, 10> prior_{};
    std::array<void**, 10> owned_buffers_{};
    std::uintptr_t base_{};
    std::byte* objects_{};
    std::byte* game_{};
    int* starts_{};
    int* ends_{};
    Allocate allocate_{};
    Release release_{};
    Layout saved_{};
    Layout target_{};
    unsigned selected_{};
    bool loaded_{};

    bool prepare(std::uintptr_t base, Layout saved, Layout target, bool loaded,
                 std::array<void**, 10>* reserved = nullptr) noexcept;
    // On success the owned buffers become the retired tables. Cancel or destruction releases them.
    bool publish_descriptors() noexcept;
    bool unchanged() const noexcept;
    bool admissible(unsigned owner, const List& list) const noexcept;
    bool saved_ranges_match() const noexcept;
    unsigned selected_lists() const noexcept;
    List snapshot(unsigned owner) const noexcept;
    void cancel() noexcept;
};

// Reserve before loading. Unit views can be published during SubObject registration.
// The caller publishes the remaining tables before final Units reconstruction.
class LoadStorage {
public:
    LoadStorage() = default;
    LoadStorage(const LoadStorage&) = delete;
    LoadStorage& operator=(const LoadStorage&) = delete;
    ~LoadStorage();

    bool reserve(std::uintptr_t base, SaveLayoutProbe probe, Layout configured) noexcept;
    Layout saved() const noexcept { return saved_; }
    Layout target() const noexcept { return target_; }
    bool publish() noexcept;

private:
    friend class LoadTransition;
    void cancel() noexcept;
    bool prepare_unit_view(unsigned owner, int slot) noexcept;
    bool reserve_object_path() noexcept;
    void* take_object_path() noexcept { return std::exchange(path_reserve_, nullptr); }
    std::uintptr_t base_{};
    ListStorage::Allocate allocate_{};
    ListStorage::Release release_{};
    void* path_reserve_{};
    Layout saved_{};
    Layout target_{};
    std::array<void**, 10> object_buffers_{};
    std::array<void**, 10> unit_buffers_{};
};

// Internal save lifecycle shared by the save dispatcher and the native walker boundaries.
class LoadTransition {
public:
    LoadTransition() = default;
    LoadTransition(const LoadTransition&) = delete;
    LoadTransition& operator=(const LoadTransition&) = delete;
    ~LoadTransition();

    static std::vector<HookRequest> plans(std::uintptr_t base, bool include_shared_result = true);
    static std::array<HookRequest, 3> shared_result_plans();
    static void reject_native_load(safetyhook::Context& context, std::uintptr_t base, const void* game) noexcept;
    bool begin(FreshInitialization& owner, void* loader, SaveLayoutProbe probe,
               std::optional<Layout> recorded_layout = {}, void* stream = nullptr) noexcept;
    bool start_reconstruction() noexcept;
    bool completed() const noexcept;
    bool commit_reconstruction() noexcept;
    void enter_objects(safetyhook::Context& context) noexcept;
    void check_object_list(safetyhook::Context& context) noexcept;
    void finish_object_list(safetyhook::Context& context) noexcept;
    void check_table_allocation(safetyhook::Context& context) noexcept;
    void return_failed_object_allocation(safetyhook::Context& context) noexcept;
    void check_object_allocation(safetyhook::Context& context) noexcept;
    void prepare_object_payload(safetyhook::Context& context) noexcept;
    void prepare_unit_registration(safetyhook::Context& context) noexcept;
    void finish_subobject(safetyhook::Context& context) noexcept;
    void provide_object_path(safetyhook::Context& context) noexcept;
    void read_unit_movement(safetyhook::Context& context) noexcept;
    void read_unit_orders(safetyhook::Context& context) noexcept;
    void load_unit_figures(safetyhook::Context& context) noexcept;
    void read_building_queue(safetyhook::Context& context) noexcept;
    void finish_building_queue(safetyhook::Context& context) noexcept;
    void check_queue_allocation(safetyhook::Context& context) noexcept;
    void read_object_path_array(safetyhook::Context& context) noexcept;
    void unwind_object_path(safetyhook::Context& context, std::uintptr_t walker, unsigned exit) noexcept;
    void finish_object_payload(safetyhook::Context& context) noexcept;
    void publish_objects(safetyhook::Context& context) noexcept;
    void return_failure(safetyhook::Context& context) noexcept;

private:
    enum class Phase { native, checked, saved, published, failed };
    bool writing_objects(const safetyhook::Context& context) const noexcept;
    bool inside_object_list(const safetyhook::Context& context) const noexcept;
    bool bound_input() const noexcept;
    bool reserve_queue_node_slot(int size) noexcept;
    bool read_movement_contents(std::byte* unit) noexcept;
    enum class RingKind { orders, gather };
    bool read_saved_ring(std::byte* list, RingKind kind, std::span<std::uint8_t> trailing = {}) noexcept;
    bool read_gather_contents(std::byte* building) noexcept;
    bool read_patrol(std::byte* order, int type) noexcept;
    bool read_unit_figures(std::byte* array) noexcept;
    bool read_queue_contents(std::byte* queue) noexcept;
    bool read_coordinate_array(std::byte* array, int stride) noexcept;
    bool native_playing_is_clear() const noexcept;
    bool apply(std::span<const HookRequest> requests) noexcept;
    void abort_walker(safetyhook::Context& context) noexcept;

    std::unique_lock<FreshInitialization::MutationGate> mutation_;
    FreshInitialization* owner_{};
    void* loader_{};
    void* stream_{};
    std::byte* game_{};
    std::byte* loading_list_{};
    std::uintptr_t loading_object_{};
    std::byte* initializing_queue_{};
    Layout saved_{};
    Layout target_{};
    Phase phase_{Phase::native};
    bool reconstruction_started_{};
    LoadStorage storage_;
    std::vector<HookRequest> to_saved_;
    std::vector<HookRequest> to_target_;
    std::vector<HookRequest> restore_saved_;
};

}
