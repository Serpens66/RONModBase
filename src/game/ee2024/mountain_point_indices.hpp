#pragma once

#include "hooks/manager.hpp"

#include <atomic>
#include <mutex>
#include <unordered_map>

namespace rf {

class MountainPointIndices {
    struct FaceIndices {
        const void* vertices{};
        std::vector<std::uint32_t> extended_indices;
    };

    enum class Capture { empty, active, failed };

    std::mutex mutex_;
    std::unordered_map<const void*, FaceIndices> faces_;
    std::atomic<Capture> capture_{};
    std::uintptr_t game_base_{};

    void clear() noexcept;
    void record(safetyhook::Context& context, std::size_t master_offset) noexcept;
    void restore(safetyhook::Context& context) noexcept;

    static void reset_hook(safetyhook::Context& context) noexcept;
    static void near_store_hook(safetyhook::Context& context) noexcept;
    static void far_store_hook(safetyhook::Context& context) noexcept;
    static void read_hook(safetyhook::Context& context) noexcept;

public:
    MountainPointIndices() = default;
    MountainPointIndices(const MountainPointIndices&) = delete;
    MountainPointIndices& operator=(const MountainPointIndices&) = delete;
    ~MountainPointIndices();

    std::vector<HookRequest> plans();
    void attach(std::uintptr_t game_base);
};

}
