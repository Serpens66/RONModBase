#pragma once

#include "hooks/manager.hpp"
#include <RoNFixes/path_tree_cache.h>

#include <array>
#include <memory>

namespace rf {
class PathTreeCache {
    struct State;
    std::unique_ptr<State> state_;
    void* original_seek_{};
    std::array<void*, 3> original_insert_{};

    static int __fastcall seek_hook(void* tree, void*, std::uint32_t key);
    template <unsigned Type>
    static void __fastcall insert_hook(void* tree, void*, std::uint32_t value, std::uint32_t key);
    static void invalidate_hook(safetyhook::Context& context) noexcept;

public:
    PathTreeCache();
    ~PathTreeCache();
    std::vector<HookRequest> plans();
    void attach(std::size_t slot_limit = 0);
    static bool read_stats(RONModBasePathTreeCacheStatsV1& result) noexcept;
    static bool read_stats(RONModBasePathTreeCacheStatsV2& result) noexcept;
};
}
