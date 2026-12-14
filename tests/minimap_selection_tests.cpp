#include "core/platform.hpp"
#include "game/ee2024/build.hpp"
#include "game/ee2024/minimap_lifecycle.hpp"
#include "game/ee2024/minimap_selection.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
constexpr unsigned down_slot = 0x754b1c;
constexpr unsigned move_slot = 0x754b10;
constexpr unsigned up_slot = 0x754b20;
constexpr unsigned draw_slot = 0x754e8c;
constexpr unsigned close_slot = 0x754a54;
constexpr unsigned activate_slot = 0x764d50;
constexpr unsigned init_rva = 0x4d35f2;
constexpr unsigned capture_rva = 0xa334f4;
constexpr unsigned non_client_capture_rva = 0xa334f0;
constexpr unsigned world_rva = 0x8061d0;
constexpr unsigned map_rva = 0xa399ac;
constexpr unsigned options_rva = 0x806204;
constexpr unsigned console_rva = 0x806210;
constexpr unsigned width_offset = 0x274;
constexpr unsigned height_offset = 0x278;
constexpr unsigned map_enabled_offset = 0x135c;
constexpr unsigned moving_offset = 0x1320;
constexpr unsigned key_iat = 0x6c53e8;

struct Pixel {
    int x, y;
    friend bool operator==(const Pixel&, const Pixel&) = default;
};

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class T>
void put(void* address, unsigned offset, T value) {
    std::memcpy(static_cast<std::uint8_t*>(address) + offset, &value, sizeof value);
}

template<class T>
T read(const void* address, unsigned offset = 0) {
    T value;
    std::memcpy(&value, static_cast<const std::uint8_t*>(address) + offset, sizeof value);
    return value;
}

template<class T>
void write_mapped(std::uint8_t* image, unsigned rva, T value) {
    auto* address = image + rva;
    DWORD protection{};
    require(VirtualProtect(address, sizeof value, PAGE_EXECUTE_WRITECOPY, &protection) != FALSE,
            "Could not make a private minimap fixture page writable");
    put(address, 0, value);
    DWORD previous{};
    require(VirtualProtect(address, sizeof value, protection, &previous) &&
            FlushInstructionCache(GetCurrentProcess(), address, sizeof value),
            "Could not publish private minimap fixture bytes");
}

using ShowCursorImport = int (WINAPI *)(BOOL);

ShowCursorImport* find_own_cursor_import() {
    // The W43 code is statically linked into this EXE. Its loader-populated
    // slot is separate from the mapped game image and every other process.
    auto* const image = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    require(image != nullptr, "Could not identify the fixture executable");
    const auto* const dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    require(dos->e_magic == IMAGE_DOS_SIGNATURE && dos->e_lfanew > 0, "Invalid fixture DOS header");
    const auto* const nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(image + dos->e_lfanew);
    require(nt->Signature == IMAGE_NT_SIGNATURE && nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC,
            "The minimap cursor fixture requires a Win32 PE image");
    const auto imports = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    require(imports.VirtualAddress != 0, "Fixture has no native imports");
    const auto* const dlls = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(image + imports.VirtualAddress);
    for (std::size_t i = 0; i < imports.Size / sizeof(*dlls) && dlls[i].Name; ++i) {
        const auto& dll = dlls[i];
        if (_stricmp(reinterpret_cast<const char*>(image + dll.Name), "user32.dll") != 0) continue;
        require(dll.OriginalFirstThunk && dll.FirstThunk, "Fixture USER32 import lacks its named thunk table");
        const auto* names = reinterpret_cast<const IMAGE_THUNK_DATA*>(image + dll.OriginalFirstThunk);
        auto* slots = reinterpret_cast<ShowCursorImport*>(image + dll.FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            const auto* name = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(image + names->u1.AddressOfData);
            if (std::strcmp(reinterpret_cast<const char*>(name->Name), "ShowCursor") == 0) return slots;
        }
    }
    throw std::runtime_error("Could not locate the fixture executable's ShowCursor import");
}

class ScopedCursorImport {
public:
    explicit ScopedCursorImport(ShowCursorImport substitute)
        : slot_(find_own_cursor_import()), original_(*slot_) {
        const auto native = reinterpret_cast<ShowCursorImport>(
            GetProcAddress(GetModuleHandleW(L"user32.dll"), "ShowCursor"));
        require(native && original_ == native, "Fixture ShowCursor import was not the native loader result");
        require(replace(substitute), "Could not protect the fixture's ShowCursor import after replacing it");
    }

    ~ScopedCursorImport() {
        if (*slot_ != original_) replace(original_);
    }
    ScopedCursorImport(const ScopedCursorImport&) = delete;
    ScopedCursorImport& operator=(const ScopedCursorImport&) = delete;

    bool restore() noexcept { return replace(original_) && *slot_ == original_; }

private:
    bool replace(ShowCursorImport target) noexcept {
        DWORD protect{};
        if (!VirtualProtect(slot_, sizeof *slot_, PAGE_READWRITE, &protect)) return false;
        const auto previous = *slot_;
        *slot_ = target;
        DWORD ignored{};
        if (VirtualProtect(slot_, sizeof *slot_, protect, &ignored)) return true;
        *slot_ = previous;
        return false;
    }

    ShowCursorImport* slot_;
    ShowCursorImport original_;
};

struct Call {
    unsigned count{};
    void* owner{};
    Pixel pixel{};
};

struct Observation {
    Call down, move, up, draw, close, activate, box, clear, reset;
    unsigned releases{}, key_requests{}, draws_at_box{};
    unsigned hides{}, shows{}, hides_at_down{}, shows_at_up{}, shows_at_activate{}, shows_at_close{};
    int cursor_delta{};
    Pixel box_far{};
    void* capture_at_close{};
    void* capture_at_activate{};
};

Observation recorded;
std::uint8_t* mapped_image{};
short key_state{};
int last_key{};
bool simulate_camera_drag{};

int WINAPI count_cursor(BOOL show) {
    if (show) {
        ++recorded.shows;
        return ++recorded.cursor_delta;
    }
    ++recorded.hides;
    return --recorded.cursor_delta;
}

short WINAPI read_test_key(int key) {
    ++recorded.key_requests;
    last_key = key;
    return key_state;
}

void mark(Call& call, const safetyhook::Context& context, bool with_pixel = false) {
    ++call.count;
    call.owner = reinterpret_cast<void*>(context.ecx);
    if (with_pixel) {
        const auto* stack = reinterpret_cast<void*>(context.esp);
        call.pixel = {read<int>(stack, 4), read<int>(stack, 8)};
    }
}

__declspec(naked) void return_void() { __asm ret }
__declspec(naked) void return_one_arg() { __asm ret 4 }
__declspec(naked) void return_two_args() { __asm ret 8 }
__declspec(naked) void return_six_args() { __asm ret 24 }

void native_down(safetyhook::Context& context) {
    mark(recorded.down, context, true);
    recorded.hides_at_down = recorded.hides;
    if (simulate_camera_drag) {
        auto* map = reinterpret_cast<void*>(context.ecx);
        put(map, moving_offset, 1);
        write_mapped(mapped_image, capture_rva, map);
    }
    context.eip = reinterpret_cast<std::uintptr_t>(return_two_args);
}
void native_move(safetyhook::Context& context) {
    mark(recorded.move, context, true);
    context.eip = reinterpret_cast<std::uintptr_t>(return_two_args);
}
void native_up(safetyhook::Context& context) {
    mark(recorded.up, context, true);
    recorded.shows_at_up = recorded.shows;
    if (simulate_camera_drag) {
        auto* map = reinterpret_cast<void*>(context.ecx);
        put(map, moving_offset, 0);
        using NativeRelease = void (__thiscall *)(void*);
        reinterpret_cast<NativeRelease>(mapped_image + 0x59dc0)(map);
    }
    context.eip = reinterpret_cast<std::uintptr_t>(return_two_args);
}
void native_draw(safetyhook::Context& context) {
    mark(recorded.draw, context);
    context.eip = reinterpret_cast<std::uintptr_t>(return_void);
}
void native_close(safetyhook::Context& context) {
    mark(recorded.close, context);
    recorded.shows_at_close = recorded.shows;
    recorded.capture_at_close = read<void*>(mapped_image + capture_rva);
    context.eip = reinterpret_cast<std::uintptr_t>(return_void);
}
void native_activate(safetyhook::Context& context) {
    mark(recorded.activate, context, true);
    recorded.shows_at_activate = recorded.shows;
    recorded.capture_at_activate = read<void*>(mapped_image + capture_rva);
    context.eip = reinterpret_cast<std::uintptr_t>(return_two_args);
}
void native_box(safetyhook::Context& context) {
    mark(recorded.box, context, true);
    const auto* stack = reinterpret_cast<void*>(context.esp);
    recorded.box_far = {read<int>(stack, 12), read<int>(stack, 16)};
    recorded.draws_at_box = recorded.draw.count;
    context.eip = reinterpret_cast<std::uintptr_t>(return_six_args);
}
void native_clear(safetyhook::Context& context) {
    mark(recorded.clear, context);
    put(reinterpret_cast<void*>(context.ecx), 0x0c, 0);
    context.eip = reinterpret_cast<std::uintptr_t>(return_one_arg);
}
void native_init(safetyhook::Context& context) {
    mark(recorded.reset, context);
    context.eip = reinterpret_cast<std::uintptr_t>(return_void);
}
void end_init_slice(safetyhook::Context& context) {
    context.eip = reinterpret_cast<std::uintptr_t>(return_void);
}

void __fastcall release_notification(void*, void*) { ++recorded.releases; }
void __fastcall unused_group_add(void*, void*, int, int, int) {}

__declspec(naked) void __cdecl invoke_init_slice(void*, void*) {
    __asm {
        push ebx
        mov ebx, [esp+12]
        mov ecx, ebx
        call dword ptr [esp+8]
        pop ebx
        ret
    }
}

constexpr std::array<std::pair<unsigned, unsigned>, 6> vslots{{
    {down_slot, 0x4c79b0}, {move_slot, 0x4c6f00}, {up_slot, 0x4c7b40},
    {draw_slot, 0x4c7f70}, {close_slot, 0x4cb980}, {activate_slot, 0x149b30},
}};

void relocate_fixture(std::uint8_t* image) {
    const auto mapped_base = read<std::uintptr_t>(image + down_slot) - vslots[0].second;
    const auto base = reinterpret_cast<std::uintptr_t>(image);
    // SEC_IMAGE may use the preferred PE base or a loader delta; verify the
    // relevant mapped addresses before normalizing this private view.
    for (const auto& [slot, target] : vslots) {
        require(read<std::uintptr_t>(image + slot) == mapped_base + target,
                "Unexpected original minimap vslot RVA");
        if (mapped_base != base) write_mapped(image, slot, base + target);
    }
    const std::array<std::pair<unsigned, unsigned>, 5> capture_operands{{
        {0x59dc5, capture_rva}, {0x59dcf, capture_rva}, {0x59dde, 0x1c150},
        {0x59de5, non_client_capture_rva}, {0x59df2, non_client_capture_rva},
    }};
    for (const auto& [operand, target] : capture_operands) {
        require(read<std::uintptr_t>(image + operand) == mapped_base + target,
                "Unexpected native capture-release operand");
        if (mapped_base != base) write_mapped(image, operand, base + target);
    }
    write_mapped(image, key_iat, reinterpret_cast<std::uintptr_t>(read_test_key));
}

std::array<rf::HookRequest, 10> probes(const std::uint8_t* image) {
    std::vector<std::uint8_t> move_guard{0x55,0x8b,0xec,0x8b,0x15,0,0,0,0};
    std::memcpy(move_guard.data() + 5, image + 0x4c6f05, 4);
    return {{
        {"observe native minimap down", 0x4c79b0, {0x55,0x8b,0xec,0x83,0xec,0x08},
         rf::HookKind::mid_hook, reinterpret_cast<void*>(native_down)},
        {"observe native minimap move", 0x4c6f00, std::move(move_guard),
         rf::HookKind::mid_hook, reinterpret_cast<void*>(native_move)},
        {"observe native minimap up", 0x4c7b40, {0x55,0x8b,0xec,0x83,0xec,0x08},
         rf::HookKind::mid_hook, reinterpret_cast<void*>(native_up)},
        {"observe native minimap draw", 0x4c7f70, {0x55,0x8b,0xec,0x83,0xe4,0xf8},
         rf::HookKind::mid_hook, reinterpret_cast<void*>(native_draw)},
        {"observe native minimap close", 0x4cb980, {0x53,0x8b,0xd9,0xc7,0x83,0x9c,0x08,0,0,0,0,0,0},
         rf::HookKind::mid_hook, reinterpret_cast<void*>(native_close)},
        {"observe native app activation", 0x149b30, {0x55,0x8b,0xec,0x56,0x8b,0x75,0x08},
         rf::HookKind::mid_hook, reinterpret_cast<void*>(native_activate)},
        {"observe extra minimap box", 0x111190, {0x55,0x8b,0xec,0x8b,0x55,0x10},
         rf::HookKind::mid_hook, reinterpret_cast<void*>(native_box)},
        {"observe selection mutation", 0x317270, {0x55,0x8b,0xec,0x83,0xe4,0xf8},
         rf::HookKind::mid_hook, reinterpret_cast<void*>(native_clear)},
        {"observe native map reinit", 0x4cbcd0, {0x55,0x8b,0xec,0x83,0xe4,0xf8},
         rf::HookKind::mid_hook, reinterpret_cast<void*>(native_init)},
        {"stop after native map reinit", 0x4d35f7, {0x8b,0x03,0x8b,0xcb,0xff,0x90,0x38,0x04,0,0},
         rf::HookKind::mid_hook, reinterpret_cast<void*>(end_init_slice)},
    }};
}

class Fixture {
public:
    explicit Fixture(std::uint8_t* image) : image_(image) {
        put(map_.data(), 0, image_ + 0x754a40);
        put(map_.data(), width_offset, 200);
        put(map_.data(), height_offset, 100);
        put(map_.data(), map_enabled_offset, std::uint8_t{1});
        put(map_.data(), 0x150, short{177});
        put(map_.data(), 0x152, short{78});
        write_mapped(image_, 0x754a40 + 0xac, reinterpret_cast<std::uintptr_t>(release_notification));
        write_mapped(image_, map_rva, map());
        write_mapped(image_, world_rva, world_.data());
        write_mapped(image_, options_rva, options_.data());
        write_mapped(image_, console_rva, static_cast<void*>(nullptr));
        write_mapped(image_, 0x8b7dfb, std::uint8_t{0});
    }

    void* map() { return map_.data(); }
    void* other() { return another_window_.data(); }
    void* capture() { return read<void*>(image_ + capture_rva); }
    void* nc_capture() { return read<void*>(image_ + non_client_capture_rva); }
    void capture(void* value) { write_mapped(image_, capture_rva, value); }
    void nc_capture(void* value) { write_mapped(image_, non_client_capture_rva, value); }
    void world_available(bool value) {
        write_mapped(image_, world_rva, value ? world_.data() : nullptr);
    }
    void replace_world() { write_mapped(image_, world_rva, next_world_.data()); }
    void enabled(bool value) { put(map_.data(), map_enabled_offset, static_cast<std::uint8_t>(value)); }
    void selecting_spot(bool value) { put(options_.data(), 0x24, static_cast<int>(value)); }
    void moving(bool value) { put(map_.data(), moving_offset, static_cast<int>(value)); }
    bool moving() const { return read<int>(map_.data(), moving_offset) != 0; }
    void scenario_lock(bool value) { write_mapped(image_, 0x8b7dfb, static_cast<std::uint8_t>(value)); }

    void selection_data(bool available) {
        write_mapped(image_, console_rva, available ? console_.data() : nullptr);
        if (!available) return;
        // A valid but empty object category lets Clear distinguish a real drag
        // from the two-axis small gesture without running native selection code.
        write_mapped(image_, 0x8061e0, world_.data());
        write_mapped(image_, 0x8061e8, world_.data());
        write_mapped(image_, 0x80620c, world_.data());
        write_mapped(image_, 0xa8d438, 1);
        write_mapped(image_, 0xa8d43c, 1);
        write_mapped(image_, 0xa8d444, group_.data());
        write_mapped(image_, 0x80ad58, category_ends_.data());
        write_mapped(image_, 0x8ab2fc, 0);
        write_mapped(image_, 0x8ab300, 1);
        for (const unsigned table : {0x80ab74, 0x80aeb0}) {
            write_mapped(image_, table + 4, 0);
            write_mapped(image_, table + 8, 0);
        }
        group_vtable_[0x18/sizeof(std::uintptr_t)] = reinterpret_cast<std::uintptr_t>(unused_group_add);
        put(group_.data(), 0, group_vtable_.data());
        put(group_.data(), 0x0c, 7);
        std::array<float, 16> projection{};
        projection[0] = projection[5] = projection[15] = 1;
        put(map_.data(), 0x8b9, std::uint8_t{1});
        put(map_.data(), 0xa48, projection);
    }
    int selected_count() const { return read<int>(group_.data(), 0x0c); }


    void click(unsigned slot, Pixel p, bool on_other = false) {
        using Handler = void (__thiscall *)(void*, int, int);
        read<Handler>(image_ + slot)(on_other ? other() : map(), p.x, p.y);
    }
    void draw() {
        using Handler = void (__thiscall *)(void*);
        read<Handler>(image_ + draw_slot)(map());
    }
    void close() {
        using Handler = void (__thiscall *)(void*);
        read<Handler>(image_ + close_slot)(map());
    }
    void activate(unsigned active, int minimized) {
        using Handler = void (__thiscall *)(void*, unsigned, int);
        read<Handler>(image_ + activate_slot)(handler_.data(), active, minimized);
    }
    void reinit() { invoke_init_slice(image_ + init_rva, map()); }

private:
    std::uint8_t* image_;
    alignas(4) std::array<std::uint8_t, 0x1360> map_{}, another_window_{};
    alignas(4) std::array<int, 16> world_{150, 150}, next_world_{150, 150};
    alignas(4) std::array<std::uint8_t, 0x100> options_{};
    alignas(4) std::array<std::uint8_t, 0x2a4> console_{};
    alignas(4) std::array<std::uint8_t, 0x9f0> group_{};
    std::array<std::uintptr_t, 7> group_vtable_{};
    std::array<int, 8> category_ends_{};
    alignas(4) std::array<std::uint8_t, 16> handler_{};
};

void require_rollback(const auto& plans, const std::uint8_t* image) {
    for (const auto& plan : plans)
        require(std::equal(plan.expected.begin(), plan.expected.end(), image + plan.rva),
                "Minimap selection rollback did not restore native bytes");
}

void verify_patched(Fixture& f) {
    key_state = 0;
    recorded = {};
    f.click(down_slot, {15, 20});
    f.click(move_slot, {25, 30});
    f.click(up_slot, {35, 40});
    f.draw();
    require(recorded.down.count == 1 && recorded.down.owner == f.map() && recorded.down.pixel == Pixel{15,20} &&
            recorded.move.count == 1 && recorded.move.pixel == Pixel{25,30} &&
            recorded.up.count == 1 && recorded.up.pixel == Pixel{35,40} &&
            recorded.draw.count == 1 && !recorded.box.count && !f.capture() && !recorded.hides && !recorded.shows,
            "Ordinary native minimap routing changed");

    key_state = static_cast<short>(0x8000);
    recorded = {};
    f.selection_data(true);
    f.click(down_slot, {120, 71});
    require(recorded.key_requests == 1 && last_key == VK_SHIFT && !recorded.down.count && f.capture() == f.map(),
            "Shift down did not acquire the minimap without forwarding a camera click");
    key_state = 0;
    f.click(move_slot, {-20, 130});
    f.draw();
    require(recorded.key_requests == 1 && recorded.move.count == 1 &&
            recorded.move.pixel == Pixel{-20,130} && recorded.box.count == 1 &&
            recorded.draws_at_box == 1 && recorded.box.owner == static_cast<std::uint8_t*>(f.map()) + 0x154 &&
            recorded.box.pixel == Pixel{0,71} &&
            recorded.box_far == Pixel{120,99},
            "Drag box did not sort and clip native event coordinates after the original draw");
    f.click(up_slot, {121, 72});
    require(!recorded.up.count && !recorded.clear.count && f.selected_count() == 7 &&
            !f.capture() && recorded.releases == 1,
            "Small owned gesture unexpectedly forwarded Up, deselected, or leaked capture");
    f.draw();
    require(recorded.draw.count == 2 && recorded.box.count == 1, "Box remained visible after Up");

    key_state = static_cast<short>(0x8000);
    recorded = {};
    f.click(down_slot, {17,20});
    f.click(up_slot, {20,20});
    require(!recorded.up.count && recorded.clear.count == 1 && f.selected_count() == 0 &&
            !f.capture() && recorded.releases == 1,
            "An exactly-three-pixel horizontal gesture did not replace the selection");
    f.selection_data(false);

    for (const auto blocked : {0, 1, 2, 3, 4, 5, 6, 7}) {
        recorded = {};
        if (blocked == 0) f.capture(f.other());
        if (blocked == 1) f.nc_capture(f.other());
        if (blocked == 2) f.world_available(false);
        if (blocked == 3) f.enabled(false);
        if (blocked == 4) f.selecting_spot(true);
        if (blocked == 6) f.moving(true);
        if (blocked == 7) f.scenario_lock(true);
        f.click(down_slot, {30, 30}, blocked == 5);
        require(recorded.down.count == 1 &&
                f.capture() == (blocked == 0 ? f.other() : nullptr) &&
                f.nc_capture() == (blocked == 1 ? f.other() : nullptr),
                "Blocked or unrelated Shift gesture did not preserve native routing and foreign capture");
        f.capture(nullptr);
        f.nc_capture(nullptr);
        f.world_available(true);
        f.enabled(true);
        f.selecting_spot(false);
        f.moving(false);
        f.scenario_lock(false);
    }

    recorded = {};
    f.click(down_slot, {10,15});
    require(f.capture() == f.map(), "Selection did not begin before focus test");
    f.activate(1, 0);
    require(f.capture() == f.map() && recorded.activate.count == 1 &&
            recorded.capture_at_activate == f.map(), "Activation gain canceled the gesture");
    f.activate(0, 1);
    require(!f.capture() && recorded.releases == 1 && recorded.activate.count == 2 &&
            !recorded.capture_at_activate && recorded.activate.pixel == Pixel{0,1},
            "Focus loss did not cancel selection or preserve native activation arguments");
    f.draw();
    f.click(up_slot, {27,33});
    require(!recorded.box.count && !recorded.clear.count && recorded.up.count == 1 &&
            recorded.up.pixel == Pixel{27,33}, "Focus loss completed a canceled gesture or consumed a later native Up");

    recorded = {};
    f.click(down_slot, {10,15});
    require(f.capture() == f.map(), "Selection did not begin before capture-loss test");
    f.capture(f.other());
    f.click(move_slot, {30, 70});
    f.draw();
    require(f.capture() == f.other() && !recorded.releases && !recorded.box.count && !recorded.clear.count,
            "Capture transfer did not cancel the old selection or changed another window's capture");
    f.capture(nullptr);

    recorded = {};
    f.click(down_slot, {10,15});
    f.replace_world();
    f.click(up_slot, {30,70});
    require(!f.capture() && recorded.releases == 1 && !recorded.clear.count &&
            recorded.up.count == 1,
            "World replacement completed the old gesture on a reused minimap");
    f.world_available(true);

    recorded = {};
    f.click(down_slot, {10,15});
    f.close();
    require(!f.capture() && recorded.releases == 1 && recorded.close.count == 1 &&
            !recorded.capture_at_close && !recorded.clear.count,
            "WorldMap close did not release its own selection before forwarding to the native close");

    recorded = {};
    f.click(down_slot, {10,15});
    f.reinit();
    f.draw();
    require(!f.capture() && recorded.releases == 1 && recorded.reset.count == 1 &&
            !recorded.box.count && !recorded.clear.count,
            "Shared minimap reinit did not cancel the old gesture on the reused object");
    require(!recorded.hides && !recorded.shows, "Selection gesture unexpectedly changed cursor balance");
}

void begin_camera_drag(Fixture& f) {
    key_state = 0;
    recorded = {};
    require(!f.moving() && !f.capture(), "Camera drag fixture did not start idle");
    f.click(down_slot, {15, 20});
    require(recorded.down.count == 1 && recorded.down.owner == f.map() && recorded.down.pixel == Pixel{15,20} &&
            f.moving() && f.capture() == f.map() && recorded.hides == 1 && !recorded.hides_at_down &&
            !recorded.shows && recorded.cursor_delta == -1,
            "Native camera drag did not acquire exactly one cursor lease");
}

void require_cursor_balanced(const Fixture& f) {
    require(!f.moving() && recorded.hides == 1 && recorded.shows == 1 && recorded.cursor_delta == 0,
            "Ending a native camera drag must restore exactly one cursor lease");
}

void verify_camera_cursor(Fixture& f) {
    simulate_camera_drag = true;

    begin_camera_drag(f);
    f.click(move_slot, {19, 25});
    f.draw();
    require(recorded.move.count == 1 && recorded.move.pixel == Pixel{19,25} &&
            !recorded.box.count && !recorded.shows && f.moving(),
            "Native camera drag Move/Draw altered the cursor or entered box mode");
    f.click(up_slot, {28, 38});
    require_cursor_balanced(f);
    require(recorded.up.count == 1 && recorded.up.owner == f.map() && recorded.up.pixel == Pixel{28,38} &&
            recorded.shows_at_up == 1 && !f.capture() && recorded.releases == 1,
            "Normal camera Up did not restore the cursor before forwarding native release");
    f.click(up_slot, {28, 38});
    require_cursor_balanced(f);

    begin_camera_drag(f);
    f.capture(f.other());
    f.click(move_slot, {55, 62});
    require_cursor_balanced(f);
    require(recorded.move.count == 1 && recorded.move.pixel == Pixel{55,62} &&
            f.capture() == f.other() && !recorded.releases,
            "Camera capture transfer changed the new owner's capture or lost the native Move");
    f.click(up_slot, {58, 65});
    require_cursor_balanced(f);
    require(recorded.up.count == 1 && recorded.shows_at_up == 1 &&
            f.capture() == f.other() && !recorded.releases,
            "A later native Up disturbed another window's capture or repeated the cursor release");
    f.capture(nullptr);

    begin_camera_drag(f);
    f.activate(1, 0);
    require(f.moving() && f.capture() == f.map() && !recorded.shows && !recorded.shows_at_activate,
            "Focus gain released an active camera drag");
    f.activate(0, 0);
    require_cursor_balanced(f);
    require(!f.capture() && recorded.releases == 1 && recorded.activate.count == 2 &&
            recorded.activate.pixel == Pixel{0,0} && recorded.shows_at_activate == 1 &&
            !recorded.capture_at_activate, "Focus loss did not finish camera cleanup before invoking native activation");
    f.activate(0, 1);
    require_cursor_balanced(f);

    begin_camera_drag(f);
    f.close();
    require_cursor_balanced(f);
    require(!f.capture() && recorded.releases == 1 && recorded.close.count == 1 &&
            recorded.shows_at_close == 1 && !recorded.capture_at_close,
            "WorldMap close did not finish camera cleanup before invoking native close");
    f.close();
    require_cursor_balanced(f);

    simulate_camera_drag = false;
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

        ScopedCursorImport cursor_import(count_cursor);
        mapped_image = image.get();
        relocate_fixture(mapped_image);
        Fixture fixture(mapped_image);
        const auto native_probes = probes(mapped_image);
        const auto base = reinterpret_cast<std::uintptr_t>(mapped_image);
        const auto selection = rf::minimap_selection::plans(base);
        const std::array lifecycle{rf::minimap_lifecycle::init_plan()};
        require(selection.size() == vslots.size(), "Unexpected minimap selection site count");
        for (const auto& entry : vslots) {
            const auto slot = entry.first;
            require(std::count_if(selection.begin(), selection.end(), [slot](const auto& plan) {
                return plan.rva == slot && plan.kind == rf::HookKind::bytes && plan.expected.size() == 4;
            }) == 1, "Minimap selection must own each audited native vslot");
        }

        rf::HookManager manager(mapped_image, identity.image_size);
        manager.install("minimap selection probes", native_probes);
        manager.install_additional("minimap lifecycle", lifecycle);
        fixture.click(down_slot, {31,41});
        require(recorded.down.count == 1 && recorded.down.pixel == Pixel{31,41},
                "Baseline vslot did not reach native Down with the original arguments");
        manager.install_additional("minimap selection", selection);
        require(manager.count() == native_probes.size() + lifecycle.size() + selection.size() && manager.recheck() == 0,
                "Minimap selection plan did not install intact");
        verify_patched(fixture);
        verify_camera_cursor(fixture);

        require(manager.remove("minimap selection") && manager.remove("minimap lifecycle"),
                "Minimap selection or lifecycle rollback failed");
        require_rollback(selection, mapped_image);
        require_rollback(lifecycle, mapped_image);
        recorded = {};
        fixture.click(down_slot, {41,51});
        require(recorded.down.count == 1 && !recorded.key_requests && !fixture.capture(),
                "Rolled-back minimap vslot still consumed native Down");
        require(manager.remove("minimap selection probes") && manager.count() == 0, "Probe rollback failed");
        require_rollback(native_probes, mapped_image);
        require(cursor_import.restore(), "Could not restore the fixture's native ShowCursor import");
        std::cout << "PASS native minimap selection gestures, cursor balance, cancellation and rollback\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
