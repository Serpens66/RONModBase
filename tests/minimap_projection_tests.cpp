#include "core/platform.hpp"
#include "game/ee2024/build.hpp"
#include "game/ee2024/minimap_projection.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>

namespace {
constexpr unsigned getter_rva = 0x4d26a0;
constexpr unsigned update_rva = 0x4d2ba0;
constexpr unsigned active_rva = 0xa335a8;
constexpr unsigned current_map_rva = 0xa399ac;
constexpr unsigned camera_rva = 0x806200;
constexpr unsigned world_rva = 0x8061d0;
constexpr unsigned camera_offset = 0x808;

struct Point {
    int x, y;
    friend bool operator==(const Point&, const Point&) = default;
};

constexpr Point native_pick{300, 500};
constexpr Point native_draw{700, 900};

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class T>
void put(void* address, unsigned offset, T value) {
    std::memcpy(static_cast<std::uint8_t*>(address) + offset, &value, sizeof(value));
}

template<class T>
T read(const void* address, unsigned offset = 0) {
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
    put(address, 0, value);
    DWORD previous{};
    require(VirtualProtect(address, sizeof(value), protection, &previous) &&
            FlushInstructionCache(GetCurrentProcess(), address, sizeof(value)),
            "Could not publish private fixture bytes");
}

void relocate_native_operands(std::uint8_t* image) {
    constexpr std::array<std::pair<unsigned, unsigned>, 13> relocations{{
        {0x4d26a4, active_rva}, {0x4d26c6, active_rva}, {0x4d2707, active_rva},
        {0x4d270d, camera_rva}, {0x4d2723, active_rva},
        {0x4d2bb7, active_rva}, {0x4d2bd3, active_rva}, {0x4d2c16, active_rva},
        {0x4d2c1c, camera_rva}, {0x4d2c32, active_rva}, {0x4d2c51, world_rva},
        {0x4d2c81, camera_rva}, {0x4d2caf, camera_rva},
    }};
    const auto mapped_base = read<std::uint32_t>(image + relocations.front().first) - active_rva;
    const auto actual_base = reinterpret_cast<std::uintptr_t>(image);
    // SEC_IMAGE can show the loader delta from a different mapping of this image.
    for (const auto& [operand, target] : relocations) {
        require(read<std::uint32_t>(image + operand) == mapped_base + target,
                "Native minimap scopes disagree about the mapped relocation base");
        if (mapped_base != actual_base) write_mapped(image, operand, actual_base + target);
    }
}

struct Observation {
    unsigned projections{}, transforms{}, accepts{}, moves{};
    std::uintptr_t render_window{}, active_at_projection{}, accept_owner{}, move_owner{};
    std::array<std::uintptr_t, 2> transformed{};
    Point projected_pixel{}, accepted_pixel{}, moved_to{};
    int plane{};
};

Observation observation;
std::uint8_t* mapped_image;
int accept_result;

__declspec(naked) void return_five_args() { __asm ret 20 }
__declspec(naked) void return_two_args() { __asm ret 8 }

void mark_native_projection(safetyhook::Context& context) {
    ++observation.projections;
    auto* const render = reinterpret_cast<void*>(context.ecx);
    const auto* const stack = reinterpret_cast<const void*>(context.esp);
    observation.render_window = context.ecx;
    observation.active_at_projection = read<std::uintptr_t>(mapped_image + active_rva);
    observation.projected_pixel = {read<int>(stack, 4), read<int>(stack, 8)};
    observation.plane = read<int>(stack, 20);
    *read<int*>(stack, 12) = native_pick.x;
    *read<int*>(stack, 16) = native_pick.y;
    put(render, 12, native_draw);
    context.eax = 0x13572468;
    context.eip = reinterpret_cast<std::uintptr_t>(return_five_args);
}

void mark_set_location(safetyhook::Context& context) {
    ++observation.moves;
    observation.move_owner = context.ecx;
    const auto* const stack = reinterpret_cast<const void*>(context.esp);
    observation.moved_to = {read<int>(stack, 4), read<int>(stack, 8)};
    context.eip = reinterpret_cast<std::uintptr_t>(return_two_args);
}

void __fastcall mark_transform(void* camera, void*) {
    if (observation.transforms < observation.transformed.size())
        observation.transformed[observation.transforms] = reinterpret_cast<std::uintptr_t>(camera);
    ++observation.transforms;
}

int __fastcall mark_accept(void* map, void*, int x, int y) {
    ++observation.accepts;
    observation.accept_owner = reinterpret_cast<std::uintptr_t>(map);
    observation.accepted_pixel = {x, y};
    return accept_result;
}

const std::array<rf::HookRequest, 2> probes{{
    {"observe native ray projector", 0x3f16a0, {0x53,0x8b,0xdc,0x83,0xec,0x08},
     rf::HookKind::mid_hook, reinterpret_cast<void*>(mark_native_projection)},
    {"observe native camera target", 0x444a60, {0x55,0x8b,0xec,0x66,0x0f,0x6e,0x55,0x08},
     rf::HookKind::mid_hook, reinterpret_cast<void*>(mark_set_location)},
}};

struct Input {
    Point pixel{125, 25};
    int width{200}, height{100};
    unsigned zoom_level{3};
    float distance{20}, stock_distance{40};
    std::array<float, 16> matrix{
        0.25f, 0.125f, 0, 0.125f, -0.125f, 0.25f, 0, 0.0625f,
        3, 5, 1, 0, 0.875f, -4.5f, 0, 1,
    };
    bool current_map{true};
    int accepted{1};
};

class Fixture {
public:
    explicit Fixture(std::uint8_t* image) : image_(image) {
        mapped_image = image;
        camera_vtable_[2] = reinterpret_cast<std::uintptr_t>(mark_transform);
        map_vtable_[0xc8 / sizeof(std::uintptr_t)] = reinterpret_cast<std::uintptr_t>(mark_accept);
        write_mapped(image_, camera_rva, main_camera_.data());
        write_mapped(image_, world_rva, world_.data());
    }

    void verify(const Input& input, Point expected_pick, Point expected_move) {
        const auto map = reinterpret_cast<std::uintptr_t>(map_.data());
        prepare(input);
        Point actual{};
        using Getter = int (__thiscall *)(void*, int*, int*);
        const auto getter = reinterpret_cast<Getter>(image_ + getter_rva);
        require(getter(map_.data(), &actual.x, &actual.y) == input.accepted,
                "Getter did not preserve the native pixel acceptance EAX");
        require(actual == expected_pick && observation.accepts == 1 && observation.accept_owner == map &&
                observation.accepted_pixel == input.pixel && !observation.moves,
                "Getter did not preserve the acceptance context or projected output");
        verify_shared(input, map);

        prepare(input);
        using Updater = void (__thiscall *)(void*);
        reinterpret_cast<Updater>(image_ + update_rva)(map_.data());
        require(!observation.accepts && observation.moves == 1 && observation.moved_to == expected_move &&
                observation.move_owner == reinterpret_cast<std::uintptr_t>(main_camera_.data()) &&
                read<int>(main_camera_.data(), 0x28c) == 1,
                "Immediate camera update did not use the projected point and native camera state");
        verify_shared(input, map);
    }

private:
    void prepare(const Input& input) {
        observation = {};
        accept_result = input.accepted;
        map_ = {};
        main_camera_ = {};
        put(map_.data(), 0, map_vtable_.data());
        put(map_.data(), 0x150, static_cast<short>(input.pixel.x));
        put(map_.data(), 0x152, static_cast<short>(input.pixel.y));
        put(map_.data(), 0x274, input.width);
        put(map_.data(), 0x278, input.height);
        put(map_.data(), camera_offset, camera_vtable_.data());
        put(map_.data(), camera_offset + 0x240, input.matrix);
        put(map_.data(), camera_offset + 0x294, input.zoom_level);
        put(map_.data(), camera_offset + 0x2f0, input.distance);
        if (input.zoom_level < 7)
            put(map_.data(), camera_offset + 0x320 + input.zoom_level * sizeof(float), input.stock_distance);
        put(map_.data(), 0x1320, 1);
        put(main_camera_.data(), 0, camera_vtable_.data());
        put(world_.data(), 0, 150);
        put(world_.data(), 4, 37);
        write_mapped(image_, current_map_rva, input.current_map ? map_.data() : nullptr);
        write_mapped(image_, active_rva, main_camera_.data());
    }

    void verify_shared(const Input& input, std::uintptr_t map) const {
        const auto main = reinterpret_cast<std::uintptr_t>(main_camera_.data());
        require(observation.projections == 1 && observation.render_window == map + 0x270 &&
                observation.projected_pixel == input.pixel && observation.plane == 20 &&
                observation.active_at_projection == map + camera_offset,
                "Native projector call did not retain its render window, pixels, plane or active camera");
        require(read<Point>(map_.data(), 0x27c) == native_draw &&
                observation.transforms == 2 && observation.transformed[0] == map + camera_offset &&
                observation.transformed[1] == main && read<std::uintptr_t>(image_ + active_rva) == main,
                "Native draw values or camera restoration were lost");
    }

    std::uint8_t* image_;
    std::array<std::uintptr_t, 3> camera_vtable_{};
    std::array<std::uintptr_t, 0xc8 / sizeof(std::uintptr_t) + 1> map_vtable_{};
    alignas(4) std::array<std::uint8_t, 0x1324> map_{};
    alignas(4) std::array<std::uint8_t, 0x360> main_camera_{};
    alignas(4) std::array<std::uint8_t, 8> world_{};
};

void verify_cases(Fixture& fixture) {
    Input perspective;
    fixture.verify(perspective, {10, 20}, {10, 20});
    perspective.accepted = 0;
    fixture.verify(perspective, {10, 20}, {10, 20});

    Input outside;
    outside.pixel = {-100, 25};
    outside.matrix = {};
    outside.matrix[0] = 0.125f;
    outside.matrix[5] = 0.125f;
    outside.matrix[15] = 1;
    fixture.verify(outside, {-16, 4}, {0, 4});
    outside.pixel = {100, 0};
    outside.matrix[5] = 0.0000152587890625f;
    fixture.verify(outside, {0, 65536}, {0, 37 * 768});

    Input fallback;
    fallback.distance = fallback.stock_distance;
    fixture.verify(fallback, native_pick, native_pick);
    fallback = {};
    fallback.current_map = false;
    fixture.verify(fallback, native_pick, native_pick);
    fallback = {};
    fallback.height = 0;
    fixture.verify(fallback, native_pick, native_pick);
    fallback = {};
    fallback.zoom_level = 7;
    fixture.verify(fallback, native_pick, native_pick);
    fallback = {};
    fallback.matrix = {};
    fixture.verify(fallback, native_pick, native_pick);
    fallback.matrix[0] = std::numeric_limits<float>::min();
    fallback.matrix[5] = 0.125f;
    fallback.matrix[15] = 1;
    fixture.verify(fallback, native_pick, native_pick);
    fallback.matrix[0] = 0.125f;
    fallback.matrix[15] = 0;
    fixture.verify(fallback, native_pick, native_pick);
}

void verify_guard(const auto& plans, rf::HookManager& manager, std::uint8_t* image) {
    for (const auto& site : plans)
        require(std::equal(site.expected.begin(), site.expected.end(), image + site.rva),
                "Could not verify the exact native minimap bytes");
    const auto& second = plans.back();
    write_mapped(image, second.rva, std::uint8_t{0x90});
    bool rejected{};
    try {
        manager.install_additional("shared minimap projection", plans);
    } catch (const std::exception&) {
        rejected = true;
    }
    write_mapped(image, second.rva, second.expected.front());
    require(rejected && manager.count() == probes.size() &&
            !manager.has_group("shared minimap projection") && manager.recheck() == 0 &&
            std::equal(plans.front().expected.begin(), plans.front().expected.end(), image + plans.front().rva),
            "Wrong native bytes did not reject both W50 sites atomically");
}
}

int wmain(int argc, wchar_t** argv) {
    try {
        require(argc == 2, "Expected the original Steam EE 2024 executable");
        const auto identity = rf::inspect_binary(argv[1]);
        require(rf::is_ee2024(identity), "Fixture executable identity rejected");
        const rf::Handle file(CreateFileW(argv[1], GENERIC_READ, FILE_SHARE_READ, nullptr,
                                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        require(file.get() && file.get() != INVALID_HANDLE_VALUE, "Could not open fixture executable");
        const rf::Handle mapped(CreateFileMappingW(file.get(), nullptr, PAGE_READONLY | SEC_IMAGE, 0, 0, nullptr));
        require(static_cast<bool>(mapped), "Could not create fixture mapping");
        const auto unmap = [](std::uint8_t* pointer) { UnmapViewOfFile(pointer); };
        const std::unique_ptr<std::uint8_t, decltype(unmap)> image(
            static_cast<std::uint8_t*>(MapViewOfFile(mapped.get(), FILE_MAP_READ, 0, 0, 0)), unmap);
        require(static_cast<bool>(image), "Could not map fixture image");
        relocate_native_operands(image.get());

        const auto plans = rf::minimap_projection::plans(reinterpret_cast<std::uintptr_t>(image.get()));
        require(plans[0].rva == 0x4d2706 && plans[1].rva == 0x4d2c15 &&
                std::all_of(plans.begin(), plans.end(), [](const auto& site) {
                    return site.expected.size() == 5 && site.kind == rf::HookKind::mid_hook &&
                           site.feature_id == rf::minimap_projection::feature;
                }), "W50 plans must own exactly the two native post-projection scopes");
        rf::HookManager manager(image.get(), identity.image_size);
        manager.install("minimap fixture probes", probes);
        Fixture fixture(image.get());
        fixture.verify({}, native_pick, native_pick);
        verify_guard(plans, manager, image.get());

        manager.install_additional("shared minimap projection", plans);
        require(manager.count() == probes.size() + plans.size() && manager.recheck() == 0,
                "W50 plan did not install intact");
        verify_cases(fixture);
        require(manager.remove("shared minimap projection"), "W50 rollback failed");
        for (const auto& site : plans)
            require(std::equal(site.expected.begin(), site.expected.end(), image.get() + site.rva),
                    "W50 rollback did not restore the original instruction");
        fixture.verify({}, native_pick, native_pick);
        require(manager.remove("minimap fixture probes") && manager.count() == 0, "Minimap probe rollback failed");
        std::cout << "PASS mapped minimap projection, native acceptance, draw output, clamp, fallback and rollback\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
