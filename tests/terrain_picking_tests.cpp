#include "core/platform.hpp"
#include "game/ee2024/build.hpp"
#include "game/ee2024/terrain_picking.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {
constexpr unsigned world_rva = 0x8061d0;
constexpr unsigned divider_start_rva = 0x8ab3ac;
constexpr unsigned divider_center_rva = 0x8ae5fc;
constexpr unsigned land_height_rva = 0x8be54c;
constexpr unsigned height_count_offset = 0x498;
constexpr unsigned height_capacity_offset = 0x49c;
constexpr unsigned height_pointer_offset = 0x4a4;
constexpr int cell_size = 192;
constexpr int world_unit = 4 * cell_size;
constexpr int original_cap = 107520;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class T>
void put_field(void* address, unsigned offset, T value) {
    std::memcpy(static_cast<std::uint8_t*>(address) + offset, &value, sizeof(value));
}

template<class T>
T read_field(const void* address, unsigned offset) {
    T value{};
    std::memcpy(&value, static_cast<const std::uint8_t*>(address) + offset, sizeof(value));
    return value;
}

template<class T>
void write_mapped(std::uint8_t* image, unsigned rva, T value) {
    auto* address = image + rva;
    DWORD protection{};
    require(VirtualProtect(address, sizeof(value), PAGE_EXECUTE_WRITECOPY, &protection) != FALSE,
            "Could not make a private fixture page writable");
    put_field(address, 0, value);
    DWORD previous{};
    require(VirtualProtect(address, sizeof(value), protection, &previous) &&
            FlushInstructionCache(GetCurrentProcess(), address, sizeof(value)),
            "Could not use altered private fixture bytes");
}

void relocate_fixture_operands(std::uint8_t* image) {
    // The loaded view can have a different base from the relocation delta in its instructions.
    // These are the absolute operands of the two audited terrain functions and their triangle helper.
    struct Operand { unsigned rva; unsigned preferred_va; };
    constexpr std::array operands{
        Operand{0x143c6c, 0xb69788}, Operand{0x143c76, 0xb694b0}, Operand{0x143c8b, 0xb69514},
        Operand{0x4670b7, 0xc061d0}, Operand{0x467106, 0xb21764}, Operand{0x4671f9, 0xb69514},
        Operand{0x467295, 0xb69514}, Operand{0x474864, 0xc061d0}, Operand{0x47486f, 0xb69c60},
        Operand{0x4748d5, 0xcae5fc}, Operand{0x4748fa, 0xc061d0}, Operand{0x474946, 0xcae5fc},
        Operand{0x47494e, 0xcbe54c}, Operand{0x474a12, 0xadcaf0}, Operand{0x474a1a, 0xadc400},
        Operand{0x474a32, 0xc061d0}, Operand{0x474a4e, 0xc061d0}, Operand{0x474aab, 0xadcaf0},
        Operand{0x474ab4, 0xadc400}, Operand{0x474aca, 0xc061d0}, Operand{0x474ae6, 0xc061d0},
    };
    const auto mapped_delta = read_field<unsigned>(image, operands.front().rva) - operands.front().preferred_va;
    const auto target_delta = reinterpret_cast<std::uintptr_t>(image) - 0x400000;
    for (const auto& operand : operands) {
        const auto mapped = read_field<unsigned>(image, operand.rva);
        require(mapped == operand.preferred_va + mapped_delta,
                "Unexpected absolute operand in the mapped terrain fixture");
        if (mapped_delta != target_delta)
            write_mapped(image, operand.rva, operand.preferred_va + target_delta);
    }
}

struct Vec3 { float x, y, z; };
struct XY {
    int x, y;
    friend bool operator==(const XY&, const XY&) = default;
};
struct RayResult {
    int hit;
    XY point;
    friend bool operator==(const RayResult&, const RayResult&) = default;
};
constexpr XY untouched{0x1234, 0x5678};
constexpr RayResult invalid_sample{0, {-1, -1}};
constexpr Vec3 down{0, 0, -4};

class TerrainFixture {
public:
    TerrainFixture(std::uint8_t* module, int width, int height)
        : image_(module), columns_(4 * width), rows_(4 * height),
          count_((columns_ + 1) * (rows_ + 1)),
          heights_(count_ + 2 * (columns_ + 1), 25.0f),
          world_data_(width * height * 0x1c), divider_(2 * divider_half) {
        put_field(world_.data(), 0, width);
        put_field(world_.data(), 4, height);
        put_field(world_.data(), 8, width * height);
        put_field(world_.data(), 0x18, columns_);
        put_field(world_.data(), 0x1c, rows_);
        set_world_data(world_data_.data());
        put_field(terrain_.data(), 0x4b7c, 4);
        put_field(terrain_.data(), height_count_offset, count_);
        put_field(terrain_.data(), height_capacity_offset, count_);
        set_height_data(heights_.data());
        for (int index = -divider_half; index < divider_half; ++index)
            divider_[divider_half + index] = index / 3 - (index % 3 < 0);
        set_divider_capacity(divider_half);
        write_mapped(image_, land_height_rva, 25.0f);
        write_mapped(image_, world_rva, world_.data());
    }

    int columns() const { return columns_; }
    int rows() const { return rows_; }

    void set_divider_capacity(int count) {
        auto* const center = divider_.data() + divider_half;
        write_mapped(image_, divider_start_rva, count ? center - count : nullptr);
        write_mapped(image_, divider_center_rva, count ? center : nullptr);
    }

    void set_world_data(void* data) { put_field(world_.data(), 0x134, data); }
    void restore_world_data() { set_world_data(world_data_.data()); }
    void set_height_data(float* data) { put_field(terrain_.data(), height_pointer_offset, data); }
    void restore_height_data() { set_height_data(heights_.data()); }
    void set_flat_height(float height, float projection_height) {
        std::ranges::fill(heights_, height);
        write_mapped(image_, land_height_rva, projection_height);
    }
    void set_height_length(int length) { put_field(terrain_.data(), height_count_offset, length); }
    void set_height_capacity(int capacity) { put_field(terrain_.data(), height_capacity_offset, capacity); }
    void restore_height_length() {
        set_height_length(count_);
        set_height_capacity(count_);
    }

    void set_water(bool water) {
        for (std::size_t offset = 2; offset < world_data_.size(); offset += 0x1c)
            world_data_[offset] = water ? 1 : 0;
    }

    RayResult sample(int cell_x, int cell_y, Vec3 origin, Vec3 direction = down) {
        using Native = int (__thiscall *)(void*, const Vec3*, const Vec3*, int, int, int*, int*);
        const auto native = reinterpret_cast<Native>(image_ + 0x4670b0);
        RayResult result{0, untouched};
        result.hit = native(terrain_.data(), &origin, &direction, cell_x, cell_y, &result.point.x, &result.point.y);
        return result;
    }

    RayResult sample_center(int cell_x, int cell_y) {
        const Vec3 origin{static_cast<float>(cell_x * cell_size + 48),
                          static_cast<float>(cell_y * cell_size + 72), 100.0f};
        return sample(cell_x, cell_y, origin);
    }

    XY convert(Vec3 origin, Vec3 direction = down) {
        using Native = void (__thiscall *)(void*, const Vec3*, const Vec3*, int*, int*);
        const auto native = reinterpret_cast<Native>(image_ + 0x474840);
        XY result = untouched;
        native(terrain_.data(), &origin, &direction, &result.x, &result.y);
        return result;
    }

private:
    // The two unadvertised rows make the original wide-world edge regression
    // observable while keeping all native reads inside the fixture allocation.
    static constexpr int divider_half = 9600;
    std::uint8_t* image_;
    int columns_;
    int rows_;
    int count_;
    alignas(4) std::array<std::uint8_t, 0x138> world_{};
    alignas(4) std::array<std::uint8_t, 0x4b80> terrain_{};
    std::vector<float> heights_;
    std::vector<std::uint8_t> world_data_;
    std::vector<int> divider_;
};

bool near_origin(XY point, Vec3 origin) {
    return std::abs(point.x - static_cast<int>(origin.x)) <= 1 &&
           std::abs(point.y - static_cast<int>(origin.y)) <= 1;
}

void check_sample_center(const RayResult& sample, int x, int y, const char* message) {
    require(sample.hit == 1 && near_origin(sample.point, Vec3{static_cast<float>(x * cell_size + 48),
                                                             static_cast<float>(y * cell_size + 72), 100}),
            message);
}
}

int wmain(int argc, wchar_t** argv) {
    try {
        require(argc == 2, "Expected the original Steam EE 2024 executable");
        const auto identity = rf::inspect_binary(argv[1]);
        require(rf::is_ee2024(identity), "Fixture executable identity rejected");
        const rf::Handle file(CreateFileW(argv[1], GENERIC_READ, FILE_SHARE_READ, nullptr,
                                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        require(file.get() && file.get() != INVALID_HANDLE_VALUE, "Could not open fixture image");
        const rf::Handle mapping(CreateFileMappingW(file.get(), nullptr, PAGE_READONLY | SEC_IMAGE, 0, 0, nullptr));
        require(static_cast<bool>(mapping), "Could not create fixture image mapping");
        const auto unmap = [](std::uint8_t* pointer) { UnmapViewOfFile(pointer); };
        const std::unique_ptr<std::uint8_t, decltype(unmap)> image(
            static_cast<std::uint8_t*>(MapViewOfFile(mapping.get(), FILE_MAP_READ, 0, 0, 0)), unmap);
        require(static_cast<bool>(image), "Could not map fixture image");
        relocate_fixture_operands(image.get());

        constexpr Vec3 small_origin{391, 590, 100};
        constexpr Vec3 slope{4, 8, -4};
        constexpr XY water_point{491, 790};
        constexpr XY land_point{466, 740};
        XY small_before{};
        RayResult small_sample_before{};
        {
            TerrainFixture stock(image.get(), 40, 40);
            small_before = stock.convert(small_origin);
            small_sample_before = stock.sample_center(3, 5);
            check_sample_center(small_sample_before, 3, 5, "Native shadowed square sample did not hit");
            require(near_origin(small_before, small_origin), "Native square conversion missed its terrain ray");
            stock.set_water(true);
            require(stock.convert(small_origin, slope) == water_point, "Native water shortcut changed");
        }
        {
            TerrainFixture wide(image.get(), 495, 37);
            const int last_x = wide.columns() - 1;
            check_sample_center(wide.sample_center(last_x, wide.rows()), last_x, wide.rows(),
                                "Expected original wide-world sampling to read its padded test row");
        }
        {
            TerrainFixture tall(image.get(), 37, 495);
            require(tall.sample_center(tall.columns() - 1, tall.rows() - 1) == invalid_sample,
                    "Expected original tall-world sample to reject a valid edge");
            const Vec3 large_y{1000, static_cast<float>(tall.rows() * cell_size - 10), 100};
            require(tall.convert(large_y).y == original_cap, "Expected original terrain conversion Y clamp");
        }

        rf::HookManager manager(image.get(), identity.image_size);
        const auto plans = rf::terrain_picking::plans(reinterpret_cast<std::uintptr_t>(image.get()));
        require(!plans.empty(), "Terrain plan is empty");
        manager.install("shared terrain picking", plans);
        require(manager.count() == plans.size() && manager.recheck() == 0,
                "Terrain picking patch and guards must all install intact");
        require(!manager.overlapping(0x4670fa, 8).empty() && !manager.overlapping(0x474976, 9).empty(),
                "Sampler and large-coordinate converter are not owned by the terrain group");

        {
            TerrainFixture stock(image.get(), 40, 40);
            require(stock.convert(small_origin) == small_before &&
                    stock.sample_center(3, 5) == small_sample_before, "Patched stock behavior changed");
            const auto miss = stock.sample(1, 1, Vec3{10, 10, 100});
            require(miss.hit == 0 && miss.point == untouched, "Triangle miss changed its native output contract");

            stock.set_water(true);
            stock.set_height_data(nullptr);
            require(stock.convert(small_origin, slope) == water_point, "Water shortcut read unavailable heights");
            stock.set_divider_capacity(1);
            require(stock.convert(small_origin, slope) == land_point,
                    "Insufficient divider capacity did not leave the water lookup before memory reads");
            stock.set_divider_capacity(0);
            require(stock.convert(small_origin, slope) == land_point,
                    "Missing divider did not return the bounded land-plane result");
            stock.set_divider_capacity(9600);
            stock.set_world_data(nullptr);
            require(stock.convert(small_origin, slope) == land_point,
                    "Missing world-data list did not skip the water shortcut");
            stock.restore_world_data();

            require(stock.sample_center(3, 5) == invalid_sample, "Null height pointer did not reject the sample");
            stock.restore_height_data();
            stock.set_height_length(1);
            require(stock.sample_center(3, 5) == invalid_sample, "Short height list did not reject the sample");
            stock.restore_height_length();
            stock.set_height_capacity(1);
            require(stock.sample_center(3, 5) == invalid_sample, "Insufficient height capacity did not reject the sample");
        }
        {
            TerrainFixture wide(image.get(), 495, 37);
            const int last_x = wide.columns() - 1;
            const int last_y = wide.rows() - 1;
            check_sample_center(wide.sample_center(last_x, last_y), last_x, last_y,
                                "Wide-world final valid sample did not hit");
            require(wide.sample_center(last_x, last_y + 1) == invalid_sample &&
                    wide.sample_center(last_x, last_y + 2) == invalid_sample &&
                    wide.sample_center(last_x + 1, last_y) == invalid_sample &&
                    wide.sample_center(-1, last_y) == invalid_sample &&
                    wide.sample_center(last_x, -1) == invalid_sample,
                    "Wide-world sampler did not reject an invalid cell");

            const Vec3 large_x{static_cast<float>(wide.columns() * cell_size - 10), 1000, 100};
            require(near_origin(wide.convert(large_x), large_x), "Wide-world conversion retained the stock X clamp");
            wide.set_height_length(1);
            const Vec3 outside{800000, 800000, 100};
            require(wide.convert(outside) == XY{(495 + 17) * world_unit, original_cap} &&
                    wide.convert(Vec3{-800000, -800000, 100}) == XY{-30720, -30720},
                    "Off-world fallback did not use independent positive and negative bounds");
        }
        {
            TerrainFixture tall(image.get(), 37, 495);
            const int last_x = tall.columns() - 1;
            const int last_y = tall.rows() - 1;
            check_sample_center(tall.sample_center(last_x, last_y), last_x, last_y,
                                "Tall-world final valid sample was rejected by the width check");
            require(tall.sample_center(last_x, last_y + 1) == invalid_sample,
                    "Tall-world sampler accepted its outer row as a cell");
            const Vec3 large_y{1000, static_cast<float>(tall.rows() * cell_size - 10), 100};
            require(near_origin(tall.convert(large_y), large_y), "Tall-world conversion retained the stock Y clamp");
        }

        {
            TerrainFixture stock(image.get(), 40, 40);
            stock.set_flat_height(192.0f, 0.0f);
            // The plane hit is 15 cells west of the true hit. Only the second
            // native candidate loop reaches that cell.
            constexpr Vec3 nominal{100 * cell_size + 50, 100 * cell_size + 72, 0};
            constexpr Vec3 origin{nominal.x + 15 * 384, nominal.y + 6 * 384, 384};
            constexpr Vec3 hit{nominal.x + 15 * cell_size, nominal.y + 6 * cell_size, 192};
            require(near_origin(stock.convert(origin, {-15, -6, -1}), hit),
                    "The extended native search did not hit in its second loop");
        }

        require(manager.remove("shared terrain picking") && manager.count() == 0,
                "Terrain picking rollback failed");
        for (const auto& plan : plans)
            require(std::equal(plan.expected.begin(), plan.expected.end(), image.get() + plan.rva),
                    "Terrain picking rollback did not restore original bytes");
        {
            TerrainFixture tall(image.get(), 37, 495);
            require(tall.sample_center(tall.columns() - 1, tall.rows() - 1) == invalid_sample,
                    "Rollback did not restore original tall-world behavior");
        }
        constexpr unsigned late_clamp = 0x4749cb;
        const auto guarded = image.get()[late_clamp];
        write_mapped(image.get(), late_clamp, static_cast<std::uint8_t>(guarded ^ 1));
        bool refused{};
        try { manager.install("shared terrain picking", plans); }
        catch (const std::runtime_error&) { refused = true; }
        require(refused && manager.count() == 0, "An altered late clamp byte did not refuse the complete group");
        write_mapped(image.get(), late_clamp, guarded);

        std::cout << "PASS native terrain picking on square, wide and tall fixtures, bounded fallback and rollback\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

