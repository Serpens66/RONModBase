#include "core/platform.hpp"
#include "game/ee2024/build.hpp"
#include "game/ee2024/minimap_drag.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>

namespace {
constexpr unsigned call_rva = 0x191c08;
constexpr unsigned render_resume_rva = 0x191c0d;
constexpr unsigned next_call_rva = 0x4440f0;
constexpr unsigned update_rva = 0x4d2ba0;
constexpr unsigned project_rva = 0x4d26a0;
constexpr unsigned set_location_rva = 0x444a60;
constexpr unsigned world_rva = 0x8061d0;
constexpr unsigned camera_rva = 0x806200;
constexpr unsigned moving_offset = 0x1320;
constexpr unsigned dirty_offset = 0x28c;

struct Point {
    int x, y;
    friend bool operator==(const Point&, const Point&) = default;
};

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

struct Observation {
    unsigned updates{}, projects{}, moves{}, resumes{};
    std::uintptr_t update_owner{}, project_owner{}, camera_owner{}, next_return{}, final_stack{};
    int moving_flag{}, camera_dirty_at_set{};
    Point target{};
};

Observation recorded;
Point mouse;
int projection_accept;
std::uintptr_t entry_stack;

__declspec(naked) void return_void() { __asm ret }
__declspec(naked) void return_two_args() { __asm ret 8 }

void observe_update(safetyhook::Context& context) {
    ++recorded.updates;
    recorded.update_owner = context.ecx;
    recorded.moving_flag = read<int>(reinterpret_cast<void*>(context.ecx), moving_offset);
    context.eip = reinterpret_cast<std::uintptr_t>(return_void);
}

void observe_projection(safetyhook::Context& context) {
    ++recorded.projects;
    recorded.project_owner = context.ecx;
    const auto* const stack = reinterpret_cast<const void*>(context.esp);
    *read<int*>(stack, 4) = mouse.x;
    *read<int*>(stack, 8) = mouse.y;
    context.eax = static_cast<std::uintptr_t>(projection_accept);
    context.eip = reinterpret_cast<std::uintptr_t>(return_two_args);
}

void observe_location(safetyhook::Context& context) {
    ++recorded.moves;
    recorded.camera_owner = context.ecx;
    recorded.camera_dirty_at_set = read<int>(reinterpret_cast<void*>(context.ecx), dirty_offset);
    const auto* const stack = reinterpret_cast<const void*>(context.esp);
    recorded.target = {read<int>(stack, 4), read<int>(stack, 8)};
    context.eip = reinterpret_cast<std::uintptr_t>(return_two_args);
}

void observe_next_call(safetyhook::Context& context) {
    ++recorded.resumes;
    recorded.next_return = read<std::uintptr_t>(reinterpret_cast<const void*>(context.esp));
    context.eip = reinterpret_cast<std::uintptr_t>(return_void);
}

void stop_slice(safetyhook::Context& context) {
    recorded.final_stack = context.esp;
    context.eip = reinterpret_cast<std::uintptr_t>(return_void);
}

__declspec(naked) void __cdecl invoke_slice(void*, void*) {
    __asm {
        mov ecx, [esp+8]
        mov entry_stack, esp
        test ecx, ecx
        call dword ptr [esp+4]
        ret
    }
}

std::array<rf::HookRequest, 5> fixture_probes(std::uint8_t* image) {
    // Mapped PE views can contain a loader delta different from the view's
    // own base. The stubs guard those exact mapped operands and skip execution.
    const auto delta = read<std::uint32_t>(image + 0x191c15) - 0xecba10U;
    require(read<std::uint32_t>(image + 0x4d26a4) == 0xe335a8U + delta,
            "Unexpected relocation delta in the native projection entry");
    std::vector<std::uint8_t> project_guard{0x55,0x8b,0xec,0xa1,0,0,0,0};
    std::vector<std::uint8_t> stop_guard{0x6a,0,0xb9,0,0,0,0};
    put(project_guard.data(), 4, 0xe335a8U + delta);
    put(stop_guard.data(), 3, 0xecba10U + delta);
    return {{
        {"observe minimap native update", update_rva, {0x55,0x8b,0xec,0x83,0xec,0x10},
         rf::HookKind::mid_hook, reinterpret_cast<void*>(observe_update)},
        {"observe minimap projection", project_rva, std::move(project_guard),
         rf::HookKind::mid_hook, reinterpret_cast<void*>(observe_projection)},
        {"observe main camera location", set_location_rva, {0x55,0x8b,0xec,0x66,0x0f,0x6e,0x55,0x08},
         rf::HookKind::mid_hook, reinterpret_cast<void*>(observe_location)},
        {"observe adjacent camera scroll", next_call_rva, {0x55,0x8b,0xec,0x83,0xe4,0xf8},
         rf::HookKind::mid_hook, reinterpret_cast<void*>(observe_next_call)},
        {"stop after adjacent native call", render_resume_rva + 5, std::move(stop_guard),
         rf::HookKind::mid_hook, reinterpret_cast<void*>(stop_slice)},
    }};
}

struct Case {
    float x{1000.0f};
    float y{2000.0f};
    std::array<int, 4> box{1004, 1005, 1997, 1998};
    Point selected{1800, 2450};
    int width{150};
    int height{37};
    int active{1};
    int accepted{1};
    std::uint8_t lock{};
    bool world_present{true};
    bool camera_present{true};
};

class Fixture {
public:
    explicit Fixture(std::uint8_t* image) : image_(image) {}

    Observation run(const Case& input, bool map_present = true) {
        map_ = {};
        world_ = {};
        camera_ = {};
        put(map_.data(), 0x10d0, input.box);
        put(map_.data(), moving_offset, input.active);
        put(world_.data(), 0, input.width);
        put(world_.data(), 4, input.height);
        put(camera_.data(), 0x304, input.x);
        put(camera_.data(), 0x308, input.y);
        put(camera_.data(), 0x35c, input.lock);
        write_mapped(image_, world_rva, input.world_present ? world_.data() : nullptr);
        write_mapped(image_, camera_rva, input.camera_present ? camera_.data() : nullptr);
        recorded = {};
        projection_accept = input.accepted;
        mouse = input.selected;
        // The real caller has a JZ before the CALL and never calls with a null map.
        invoke_slice(image_ + (map_present ? call_rva : call_rva - 2), map_present ? map_.data() : nullptr);
        require(recorded.resumes == 1 &&
                recorded.next_return == reinterpret_cast<std::uintptr_t>(image_ + render_resume_rva + 5) &&
                recorded.final_stack == entry_stack - sizeof(std::uintptr_t),
                "Minimap call did not resume at the next native CALL or changed the stack");
        require(!recorded.updates || recorded.update_owner == reinterpret_cast<std::uintptr_t>(map_.data()),
                "Native minimap updater received the wrong WorldMap");
        require(!recorded.projects || recorded.project_owner == reinterpret_cast<std::uintptr_t>(map_.data()),
                "Native projection received the wrong WorldMap");
        require(!recorded.moves || recorded.camera_owner == reinterpret_cast<std::uintptr_t>(camera_.data()),
                "Location call received the wrong Camera");
        require(read<int>(map_.data(), moving_offset) == input.active, "Hook changed native drag state");
        require(read<int>(camera_.data(), dirty_offset) == (recorded.moves ? 1 : 0) &&
                recorded.camera_dirty_at_set == 0, "Drag did not flag the camera after a move");
        return recorded;
    }

private:
    std::uint8_t* image_;
    alignas(4) std::array<std::uint8_t, 0x1324> map_{};
    alignas(4) std::array<std::uint8_t, 8> world_{};
    alignas(4) std::array<std::uint8_t, 0x360> camera_{};
};

void expect_target(Fixture& fixture, const Case& input, Point target, const char* message) {
    const auto result = fixture.run(input);
    require(!result.updates && result.projects == 1 && result.moves == 1 && result.target == target, message);
}

void expect_suspended(Fixture& fixture, const Case& input, unsigned projections = 0) {
    const auto result = fixture.run(input);
    require(!result.updates && result.projects == projections && !result.moves,
            "Suspended drag moved the camera or ran the old periodic updater");
}

void verify_patched(Fixture& fixture) {
    Case inactive;
    inactive.active = 0;
    const auto old = fixture.run(inactive);
    require(old.updates == 1 && old.moving_flag == 0 && !old.projects && !old.moves,
            "Inactive drag did not preserve the original periodic call");
    const auto missing_map = fixture.run(inactive, false);
    require(!missing_map.updates && !missing_map.projects && !missing_map.moves,
            "Null WorldMap did not follow the original caller's bypass");

    Case rounding;
    rounding.x = 1000.75f;
    rounding.y = 600.75f;
    rounding.box = {1001, 1002, 599, 600};
    rounding.selected = {700, 1};
    rounding.lock = 2;
    expect_target(fixture, rounding, {699, 2}, "Native drag offset or fractional truncation differed");

    Case outside;
    outside.accepted = 0;
    outside.selected = {-200, 60000};
    expect_target(fixture, outside, {-4, 28418},
                  "Drag did not clamp the projected point before applying the offset");
    outside.selected = {200000, -400};
    expect_target(fixture, outside, {115195, 2}, "World axes were clamped to the wrong rectangle");

    Case extent;
    extent.height = 201;
    extent.x = 40000;
    extent.y = 40000;
    extent.box = {60000, 60000, 20000, 20000};
    extent.selected = {40000, 40000};
    expect_target(fixture, extent, {20000, 60000}, "Exact +20000/-20000 offset was rejected");
    extent.box = {60001, 60000, 20000, 20000};
    expect_suspended(fixture, extent);
    extent.box = {60000, 60000, 19999, 20000};
    expect_suspended(fixture, extent);

    Case unchanged;
    unchanged.x = 2000.75f;
    unchanged.y = 3000.75f;
    unchanged.box = {2000, 2001, 3000, 3001};
    unchanged.selected = {2000, 3000};
    expect_suspended(fixture, unchanged, 1);

    Case invalid;
    invalid.lock = 4;
    expect_suspended(fixture, invalid);
    invalid = {};
    invalid.camera_present = false;
    expect_suspended(fixture, invalid);
    invalid = {};
    invalid.world_present = false;
    expect_suspended(fixture, invalid);
    invalid = {};
    for (const int width : {0, -1, 65536}) {
        invalid.width = width;
        expect_suspended(fixture, invalid);
    }
    invalid = {};
    invalid.height = 0;
    expect_suspended(fixture, invalid);
    invalid = {};
    invalid.x = std::numeric_limits<float>::quiet_NaN();
    expect_suspended(fixture, invalid);
    invalid = {};
    invalid.y = std::numeric_limits<float>::infinity();
    expect_suspended(fixture, invalid);
}

void require_rollback(const auto& plans, const std::uint8_t* image) {
    for (const auto& site : plans)
        require(std::equal(site.expected.begin(), site.expected.end(), image + site.rva),
                "Minimap drag rollback did not restore the original bytes");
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

        const auto probes = fixture_probes(image.get());
        rf::minimap_drag::Dispatch dispatch;
        const auto plans = rf::minimap_drag::Dispatch::plans();
        require(std::count_if(plans.begin(), plans.end(), [](const auto& plan) {
                    return plan.rva == call_rva && plan.kind == rf::HookKind::mid_hook;
                }) == 1, "The minimap plan must own the verified periodic native call");
        rf::HookManager manager(image.get(), identity.image_size);
        manager.install("minimap fixture probes", probes);
        Fixture fixture(image.get());

        const auto baseline = fixture.run({});
        require(baseline.updates == 1 && baseline.moving_flag == 1 && !baseline.projects && !baseline.moves,
                "The original CALL did not pass the native active drag state");
        manager.install_additional("shared minimap drag", plans);
        require(manager.count() == probes.size() + plans.size() && manager.recheck() == 0,
                "Minimap drag plan did not install intact");
        dispatch.attach(reinterpret_cast<std::uintptr_t>(image.get()), false);
        const auto hud_only = fixture.run({});
        require(hud_only.updates == 1 && hud_only.moving_flag == 1 && !hud_only.moves,
                "A HUD-only hook preserves the stock periodic camera update");
        dispatch.attach(reinterpret_cast<std::uintptr_t>(image.get()), true);
        verify_patched(fixture);

        require(manager.remove("shared minimap drag"), "Minimap drag rollback failed");
        require_rollback(plans, image.get());
        const auto after = fixture.run({});
        require(after.updates == 1 && after.moving_flag == 1 && !after.projects && !after.moves,
                "Minimap rollback did not restore native call behavior");
        require(manager.remove("minimap fixture probes") && manager.count() == 0, "Minimap probe rollback failed");
        require_rollback(probes, image.get());
        std::cout << "PASS native minimap drag continuation, offsets, clipping, rounding, fallback and rollback\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

