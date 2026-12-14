#include "random_ranges.hpp"

#include <algorithm>
#include <cstring>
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
