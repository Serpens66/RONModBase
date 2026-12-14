#pragma once

#include "game/ee2024/tree_data.hpp"

#include <RoNFixes/tree_visuals.h>

#include <array>
#include <map>

namespace rf::tree_visuals {

using Profile = std::array<std::wstring, 256>;
bool read_profile(Profile& profile, std::span<const RONModBaseTreeVariantV1> ranges);

class Dispatch {
public:
    ~Dispatch();
    void attach(std::uintptr_t base) noexcept;
    static std::vector<HookRequest> plans(std::uintptr_t base);
    std::map<std::wstring, Profile, std::less<>> profiles;

    void reload(std::uintptr_t graphics) noexcept;
    void close(std::uintptr_t graphics) noexcept;
    tree_data::Pair pick(int x, int y) const noexcept;
    void clear() const noexcept;
    void discard(int x, int y) const noexcept;
    void flush(std::uintptr_t graphics) const noexcept;
    void shadows(std::uintptr_t graphics, bool high) const noexcept;
    void highlight(std::uintptr_t stock, void* coordinates, std::uint32_t color, int mode) const noexcept;

private:
    bool ready() const noexcept;

    std::uintptr_t image_{};
    std::uintptr_t graphics_{};
    std::uintptr_t tileset_{};
    std::uintptr_t render_map_{};
    bool loading_{};
    std::vector<tree_data::Pair> loaded_;
    std::array<tree_data::Pair, 256> routes_{};
};

}
