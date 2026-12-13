#pragma once

#include "hooks/manager.hpp"
#include <RoNFixes/simulation.h>

namespace rf {

class SimulationStateDispatch {
    struct Subscriber {
        std::string owner;
        RONModBaseSimulationStateV1 state;
    };
    std::vector<Subscriber> subscribers_;
    bool attached_{};
    void* original_save_{};
public:
    ~SimulationStateDispatch();
    void attach();
    void subscribe(std::string_view owner, const RONModBaseSimulationStateV1& state);
    void remove_last() noexcept;
    std::vector<HookRequest> plans(std::uintptr_t base);
    [[nodiscard]] std::vector<std::uint8_t> encode() const;
    bool decode(std::span<const std::uint8_t> payload) const;
    std::uint32_t checksum() const noexcept;
    void reset() const noexcept;
    int save(void* native_save, void* stream, std::uintptr_t base) const noexcept;
    int load(void* native_load, void* stream, std::uintptr_t base) const noexcept;
};

}
