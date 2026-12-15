#pragma once

#include "hooks/manager.hpp"

#include <RoNFixes/world_generation.h>

#include <array>
#include <map>
#include <optional>

namespace rf::world_generation {

inline constexpr char feature[] = "new_world_generation";
using ForestFilter = std::array<std::uint8_t, RONMODBASE_FOREST_FILTER_BYTES>;
using ForestFilters = std::map<std::wstring, ForestFilter, std::less<>>;
using OilPolicies = std::map<std::wstring, RONModBaseGeneratedOilPolicyV1, std::less<>>;
HookRequest forest_filter_plan(std::uintptr_t base);
HookRequest hidden_tree_cleanup_plan(std::uintptr_t base);
HookRequest mountain_tree_cleanup_guard();
bool finish_generated_mountains(std::uintptr_t base, const void* world) noexcept;
bool read_mountain_report(RONModBaseGeneratedMountainDiagnosticsV1& out) noexcept;
std::array<HookRequest, 2> orphaned_forest_plans();
std::array<HookRequest, 3> edge_canal_guard_plans(std::uintptr_t base);
std::array<HookRequest, 2> large_world_resource_assignment_plans();

class Dispatch {
public:
    ~Dispatch();
    std::vector<HookRequest> plans(std::uintptr_t base);
    void attach(std::uintptr_t base, const RONModBaseWorldGeneratorV1& generator,
                ForestFilters forest_filters = {}, std::uint32_t ground_rules = 0, OilPolicies oil_policies = {}) noexcept;

    void make_map(void* map, int players, int style, int mode) const;
    bool try_generate(void* map, void* world, int players) const;
    void apply_ground() const noexcept;
    void filter_forest() const noexcept;
    void distribute_oil() const noexcept;
    void remove_hidden_trees(bool after_transitions) const noexcept;
    void observe_block_write(std::uintptr_t world, std::uintptr_t caller, int x, int y, bool blocked) const noexcept;
    std::uintptr_t continuation() const noexcept;
    bool cleans_mountains() const noexcept {
        return (ground_rules_ & RONMODBASE_GENERATED_GROUND_CLEAR_ROCK_TREES) != 0;
    }

private:
    std::uintptr_t image_{};
    RONModBaseWorldGeneratorV1 generator_{};
    ForestFilters forest_filters_;
    OilPolicies oil_policies_;
    std::uint32_t ground_rules_{};
    void* original_map_{};
};

inline constexpr std::size_t ground_snapshot_limit = 1024 * 1024;
std::vector<std::uint8_t> save_ground(std::uintptr_t image);
class GroundCheckpoint {
public:
    // The wire data can be checked while native reconstruction has yet to build a world.
    static std::optional<GroundCheckpoint> parse(std::span<const std::uint8_t> snapshot);
    bool matches_world(std::uintptr_t image) const noexcept;
    bool restore(std::uintptr_t image) && noexcept;
private:
    GroundCheckpoint() = default;
    int width_{};
    int height_{};
    int variants_{};
    std::uint32_t checksum_{};
    std::wstring name_;
    std::vector<std::uint8_t> textures_;
};
std::uint32_t ground_checksum(std::uintptr_t image) noexcept;
void clear_ground() noexcept;

int planned_ground(std::uintptr_t world, int x, int y) noexcept;
int planned_ground(std::uintptr_t world, int cell) noexcept;

}
