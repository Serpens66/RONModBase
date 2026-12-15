#include "random_ranges.hpp"
#include "selection_call.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <limits>
#include <windows.h>

namespace rf::random_ranges {
namespace {

template<std::size_t Size>
bool read(std::uintptr_t address, std::array<std::uint8_t, Size>& bytes) noexcept {
    SIZE_T copied{};
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address),
                             bytes.data(), bytes.size(), &copied) && copied == bytes.size();
}

template<std::size_t Size>
bool matches(const std::uint8_t* actual, const std::array<std::uint8_t, Size>& expected) noexcept {
    return std::equal(expected.begin(), expected.end(), actual);
}

template<std::size_t Size>
bool matches(const std::uint8_t* actual, const std::uint8_t (&expected)[Size]) noexcept {
    return std::equal(std::begin(expected), std::end(expected), actual);
}

// The original caller compares the next state with the region length and its
// starting state. Advance the one-based cycle modulo 2^bit_width(length).
__declspec(naked) void advance_resource_candidate() {
    __asm {
        push eax
        push ebx
        bsr ebx, edx
        jnz width_found
        xor ebx, ebx
    width_found:
        inc ebx
        dec ecx
        imul ecx, ecx, 6c078965h
        add ecx, 3c6ef35fh
        push ecx
        mov ecx, ebx
        mov eax, 1
        shl eax, cl
        dec eax
        pop ecx
        and ecx, eax
        inc ecx
        pop ebx
        pop eax
        ret
    }
}

__declspec(naked) void advance_terrain_candidate() {
    __asm {
        // Terrain's loop has the roles of the state and length registers reversed.
        xchg ecx, edx
        call advance_resource_candidate
        xchg ecx, edx
        ret
    }
}

HookRequest seed_plan(const char* name, std::uint32_t site, std::vector<std::uint8_t> expected) {
    auto wide = expected;
    wide[3] = 0xff;
    wide[4] = 0x7f;
    return {name, site, std::move(expected), HookKind::bytes, nullptr, nullptr,
            wide_region_candidates_feature, "ronmodbase", std::move(wide)};
}

HookRequest step_plan(const char* name, std::uintptr_t image, std::uint32_t site,
                      std::vector<std::uint8_t> expected, void (*step)()) {
    auto replacement = selection_call::bytes(image + site, reinterpret_cast<std::uintptr_t>(step));
    replacement.resize(expected.size(), 0x90);
    return {name, site, std::move(expected), HookKind::bytes, nullptr, nullptr,
            wide_region_candidates_feature, "ronmodbase", std::move(replacement)};
}

template<class T>
bool read_value(std::uintptr_t address, T& value) noexcept {
    SIZE_T copied{};
    return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address),
                                         &value, sizeof(value), &copied) && copied == sizeof(value);
}

int __stdcall select_weighted_region(void* rng, std::uintptr_t head, int count, std::uintptr_t image) noexcept {
    using Draw = int (__thiscall *)(void*, int, int);
    const auto draw = reinterpret_cast<Draw>(image + 0x639d70);
    if (!rng || count < 2) return 0;

    constexpr std::size_t region_count = 128;
    constexpr std::uintptr_t region_stride = 0x88;
    std::array<int, region_count> weights{};
    std::uintptr_t regions{}, table{};
    auto readable_weights = read_value(image + 0x8061b8, regions) && regions &&
        read_value(regions + 0x10, table) && table;
    std::int64_t total{};
    struct Node { std::uintptr_t next, previous; int region; };
    static_assert(offsetof(Node, region) == 8);
    auto current = head;
    if (count >= static_cast<int>(region_count)) {
        draw(rng, 0, 0xffff);
        return 0;
    }
    for (int index = 0; index < count; ++index) {
        Node node{};
        if ((index && current == head) || !read_value(current, node)) {
            // Consume the stock draw without asking the continuation to follow a broken chain.
            draw(rng, 0, 0xffff);
            return 0;
        }
        if (readable_weights) {
            const auto region = node.region;
            auto& weight = weights[index];
            readable_weights = region > 0 && region < 127 &&
                read_value(table + region * region_stride + 0x70, weight) && weight >= 0;
            if (readable_weights) total += weight;
        }
        current = node.next;
    }
    if (current != head) {
        draw(rng, 0, 0xffff);
        return 0;
    }
    if (!readable_weights || total > (std::numeric_limits<int>::max)()) return draw(rng, 0, 0xffff) % count;
    if (!total) return 0;

    auto remainder = draw(rng, 0, (std::numeric_limits<int>::max)()) % static_cast<int>(total);
    for (int index = 0; index < count; ++index) {
        if (remainder < weights[index]) return index;
        remainder -= weights[index];
    }
    return 0;
}

__declspec(naked) void choose_resource_region() {
    __asm {
        mov eax, [esp]
        sub eax, 28f49dh
        push eax
        push dword ptr [ebx + 0ch]
        push dword ptr [ebx + 10h]
        push ecx
        call select_weighted_region
        mov esi, eax
        ret 8
    }
}

__declspec(naked) void choose_terrain_region() {
    __asm {
        mov eax, [esp]
        sub eax, 2a819eh
        push eax
        push dword ptr [ebp - 54h]
        push dword ptr [ebp - 50h]
        push ecx
        call select_weighted_region
        mov [ebp - 10h], eax
        ret 8
    }
}

bool native_padding_calls(std::uintptr_t image) noexcept {
    constexpr unsigned first = 0x54bb2b;
    constexpr unsigned last = 0x54c706;
    std::array<std::uint8_t, last - first> bytes;
    if (!read(image + first, bytes)) return false;

    // Five writers and the shared package reader use Random::get(0, 2).
    // Check the argument setup and the complete relative call in each path.
    constexpr std::uint8_t add[]{0x74,0x18,0x6a,0x02,0x6a,0x00,0x8d,0x8e,0x14,0x02,0,0,0xe8,0x34,0xe2,0x0e,0};
    constexpr std::uint8_t group_first[]{0x6a,0x02,0x6a,0x00,0x8d,0x8b,0x14,0x02,0,0,0xe8,0xc4,0xdf,0x0e,0};
    constexpr std::uint8_t group_next[]{0x74,0x16,0x6a,0x02,0x6a,0x00,0x8d,0x8b,0x14,0x02,0,0,0xe8,0x12,0xde,0x0e,0};
    constexpr std::uint8_t count[]{0x74,0x13,0x6a,0x02,0x6a,0x00,0x8d,0x8e,0x14,0x02,0,0,0xe8,0x41,0xdd,0x0e,0};
    constexpr std::uint8_t selection[]{0x74,0x13,0x6a,0x02,0x6a,0x00,0x8d,0x8e,0x14,0x02,0,0,0xe8,0x1d,0xdc,0x0e,0};
    constexpr std::uint8_t receive[]{0x74,0x13,0x6a,0x02,0x6a,0x00,0x8d,0x4d,0xe8,0xe8,0x6a,0xd6,0x0e,0};
    return matches(bytes.data(), add) &&
           matches(bytes.data() + (0x54bd9d - first), group_first) &&
           matches(bytes.data() + (0x54bf4d - first), group_next) &&
           matches(bytes.data() + (0x54c01e - first), count) &&
           matches(bytes.data() + (0x54c142 - first), selection) &&
           matches(bytes.data() + (0x54c6f8 - first), receive);
}

}

std::array<HookRequest, 4> wide_region_candidate_plans(std::uintptr_t image) {
    return {{
        seed_plan("regional_resource_seed", 0x290713, {0x68,0xff,0xff,0,0,0x6a,0,0xe8,0x51,0x96,0x3a,0}),
        seed_plan("regional_terrain_seed", 0x2a2fda, {0x68,0xff,0xff,0,0,0x6a,0,0xe8,0x8a,0x6d,0x39,0}),
        step_plan("regional_resource_cycle", image, 0x291506,
                  {0xf6,0xc1,1,0x74,6,0x81,0xf1,0,0x68,1,0,0xd1,0xf9}, advance_resource_candidate),
        step_plan("regional_terrain_cycle", image, 0x2a3390,
                  {0xf6,0xc2,1,0x74,6,0x81,0xf2,0,0x68,1,0,0xd1,0xfa}, advance_terrain_candidate),
    }};
}

std::array<HookRequest, 2> weighted_region_choice_plans(std::uintptr_t image) {
    std::array plans{
        step_plan("weighted_resource_region", image, 0x28f498,
                  {0xe8,0xd3,0xa8,0x3a,0,0x99,0xf7,0xfe,0x8b,0xf2}, choose_resource_region),
        step_plan("weighted_terrain_region", image, 0x2a8199,
                  {0xe8,0xd2,0x1b,0x39,0,0x99,0xf7,0x7d,0xac,0x89,0x55,0xf0}, choose_terrain_region),
    };
    for (auto& plan : plans) plan.feature_id = "weighted_region_choice";
    return plans;
}

command_framing::Padding integer_mapping(std::uintptr_t image) noexcept {
    using enum command_framing::Padding;
    constexpr unsigned first = 0x639d70;
    constexpr unsigned last = cbp_integer_rva + cbp_integer_tail.size();
    std::array<std::uint8_t, last - first> bytes;
    if (!image || !read(image + first, bytes)) return none;

    // The audited bounds 0 and 2 bypass the diagnostic block. Compare the
    // reachable RNG code, including its instructions with rebased operands.
    std::uint8_t entry[]{
        0x55,0x8b,0xec,0x6a,0xff,0x68,0,0,0,0,0x64,0xa1,0,0,0,0,
        0x50,0x83,0xec,0x2c,0x53,0x56,0x57,0xa1,0,0,0,0,0x33,0xc5,0x50,0x8d,
        0x45,0xf4,0x64,0xa3,0,0,0,0,0x8b,0xc1,0x89,0x45,0xf0,0x8b,0x5d,0x08,0x8b,0x7d,0x0c
    };
    const auto seh_target = image + 0x6b22d0;
    const auto cookie = image + 0x8060a4;
    static_assert(sizeof(image) == 4);
    std::memcpy(entry + 6, &seh_target, sizeof(seh_target));
    std::memcpy(entry + 24, &cookie, sizeof(cookie));
    constexpr std::uint8_t bounds[]{0x7f,0x0c,0x81,0xff,0xff,0xff,0,0,0x0f,0x8e,0xcc,0,0,0};
    constexpr std::uint8_t advance[]{
        0x3b,0xdf,0x75,0x16,0x8b,0xc3,0x8b,0x4d,0xf4,0x64,0x89,0x0d,0,0,0,0,
        0x59,0x5f,0x5e,0x5b,0x8b,0xe5,0x5d,0xc2,0x08,0,0x7e,0x06,0x33,0xdf,0x33,0xfb,
        0x33,0xdf,0x69,0x08,0x0d,0x66,0x19,0,0x2b,0xfb,0x81,0xc1,0x5f,0xf3,0x6e,0x3c,0x89,0x08
    };
    constexpr std::uint8_t epilogue[]{0x64,0x89,0x0d,0,0,0,0,0x59,0x5f,0x5e,0x5b,0x8b,0xe5,0x5d,0xc2,0x08,0};
    static_assert(sizeof(entry) == check_rva - first && sizeof(bounds) == 0x639db7 - (check_rva + stock_check.size()));
    static_assert(sizeof(advance) == scale_rva - 0x639e83);
    static_assert(sizeof(epilogue) + scale_rva + stock_scale.size() == last - 2);
    if (!matches(bytes.data(), entry)) return none;

    // Check the shared bounds and exit path before identifying a policy.
    // The CBP tail starts immediately after the signed bound swap.
    const auto* check = bytes.data() + (check_rva - first);
    const auto* scale = bytes.data() + (scale_rva - first);
    const auto* branch = bytes.data() + (0x639e83 - first);
    const auto shares_stock_bounds =
        matches(check, stock_check) && matches(check + stock_check.size(), bounds);
    constexpr auto common_advance_size = cbp_integer_rva - 0x639e83;
    if (shares_stock_bounds && std::equal(advance, advance + common_advance_size, branch) &&
        matches(bytes.data() + (cbp_integer_rva - first), cbp_integer_tail)) {
        auto actual_float = stock_float;
        auto actual_script_float = stock_float;
        return read(image + float_rva, actual_float) && actual_float == cbp_float &&
               read(image + script_float_rva, actual_script_float) && actual_script_float == cbp_float
            ? cbp_alpha11 : none;
    }

    if (!matches(branch, advance)) return none;
    if (matches(check, mixed_check) && matches(scale, mixed_scale)) return mixed_multiply_high;
    if (shares_stock_bounds && matches(scale, stock_scale) &&
        matches(scale + stock_scale.size(), epilogue)) return vanilla;
    return none;
}

command_framing::Padding network_padding(std::uintptr_t image) noexcept {
    const auto mapping = integer_mapping(image);
    return mapping != command_framing::Padding::none && native_padding_calls(image)
        ? mapping : command_framing::Padding::none;
}

}
