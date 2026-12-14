#include "game/ee2024/minimap_selection_candidates.hpp"
#include <windows.h>
#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace {
using rf::minimap_selection::Point;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template <class T>
void put(void* data, unsigned offset, T value) {
    std::memcpy(static_cast<std::uint8_t*>(data) + offset, &value, sizeof value);
}
template <class T>
T read(void* data, unsigned offset) {
    T value;
    std::memcpy(&value, static_cast<std::uint8_t*>(data) + offset, sizeof value);
    return value;
}

unsigned clears, sounds, attempts;
std::array<bool, 8> members;
bool reject_military;

void __fastcall clear(void* group, void*, int arg) {
    if (arg == -1) ++clears;
    put(group, 0xc, 0);
    members = {};
}
int __fastcall member(void*, void*, int index, int owner, int alive) {
    return owner == 1 && alive == 1 && members.at(index);
}
void __fastcall add(void* group, void*, int index, int owner, int flag) {
    if (owner != 1 || flag != 0) return;
    ++attempts;
    if (reject_military && index == 2) return;
    // Native Add may add the clicked unit's captain instead.
    if (index == 2) index = 7;
    members.at(index) = true;
    put(group, 0xc, read<int>(group, 0xc) + 1);
}
void __fastcall sound(void*, void*) { ++sounds; }
int __fastcall on_map(void* object, void*) { return read<int>(object, 0x20); }
int __fastcall is_wall(void* object, void*) { return read<int>(object, 0x24); }

void jmp(std::uint8_t* image, unsigned rva, std::uintptr_t function) {
    put(image, rva, std::uint8_t{0xe9});
    put(image, rva + 1, function - reinterpret_cast<std::uintptr_t>(image + rva + 5));
}

class Fixture {
public:
    explicit Fixture(std::uint8_t* image) : image_(image) {
        constexpr unsigned stride = 0x1c;
        constexpr int owner = 1;
        constexpr int play = 2;
        put(image_, 0xa399ac, map_.data());
        put(image_, 0x8061d0, console_.data());
        put(image_, 0x8061e0, console_.data());
        put(image_, 0x8061e8, console_.data());
        put(image_, 0x806204, options_.data());
        put(image_, 0x80620c, console_.data());
        put(image_, 0x806210, console_.data());
        put(console_.data(), 0x298, owner);
        put(console_.data(), 0x2a0, play);
        put(image_, 0xa8d438, 3);
        put(image_, 0xa8d43c, 3);
        put(image_, 0xa8d444, groups_.data());
        put(image_, 0x8ab2fc, 0);
        put(image_, 0x8ab300, 8);
        put(image_, 0x80ad58, ends_.data());
        ends_[owner] = 8;
        put(image_, 0x80ab74 + owner * stride + 4, 8);
        put(image_, 0x80ab74 + owner * stride + 8, 8);
        put(image_, 0x80ab74 + owner * stride + 0x10, objects_.data());
        put(image_, 0x80aeb0 + owner * stride + 4, 8);
        put(image_, 0x80aeb0 + owner * stride + 8, 8);
        put(image_, 0x80aeb0 + owner * stride + 0x10, units_.data());
        group_table_[0x18/4] = reinterpret_cast<std::uintptr_t>(add);
        put(groups_.data(), play * 0x9f0, group_table_.data());
        object_table_[0x1c/4] = reinterpret_cast<std::uintptr_t>(is_wall);
        object_table_[0xbc/4] = reinterpret_cast<std::uintptr_t>(on_map);
        put(map_.data(), 0x274, 128);
        put(map_.data(), 0x278, 128);
        put(map_.data(), 0x808 + 0xb1, std::uint8_t{1});
        std::array<float, 16> projection{};
        projection[0] = projection[5] = 1.f / 256;
        projection[15] = 1;
        put(map_.data(), 0xa48, projection);
        jmp(image_, 0x317270, reinterpret_cast<std::uintptr_t>(clear));
        jmp(image_, 0x30f8f0, reinterpret_cast<std::uintptr_t>(member));
        jmp(image_, 0x3162c0, reinterpret_cast<std::uintptr_t>(sound));
        require(FlushInstructionCache(GetCurrentProcess(), image_, 0xaa0000) != FALSE, "Could not publish test stubs");

        set(1, {12, 8}, 0x32, 0, true, true, false);
        set(2, {16, 8}, 82, 0, true, true, false);
        set(3, {12, 8}, 83, 0, true, true, true);
        set(4, {12, 8}, 84, 0, true, false, false);
        set(5, {12, 8}, 85, 0, false, true, false);
        set(6, {200, 8}, 86, 0, true, true, false);
        set(7, {200, 8}, 87, 0, true, true, false);
        units_[0] = 1;
    }

    void run(Point from = {69, 64}, Point to = {65, 60}) {
        clears = sounds = attempts = 0;
        rf::minimap_selection::select_units(reinterpret_cast<std::uintptr_t>(image_),
                                            reinterpret_cast<std::uintptr_t>(map_.data()), from, to);
    }

    void verify() {
        run();
        require(clears == 1 && attempts == 1 && sounds == 1 && members[7] && !members[1],
                "Military pass did not preserve native captain substitution or excludes");
        reject_military = true;
        run();
        require(clears == 1 && attempts == 3 && sounds == 1 && members[1] && !members[2] && !members[7],
                "Native military add rejection did not enable civilian fallback");
        run({0, 0}, {3, 0});
        require(clears == 1 && attempts == 0 && sounds == 0, "Empty completed gesture did not clear the selection");
        run({65, 60}, {67, 62});
        require(clears == 0, "Click-size gesture modified selection");
        put(image_, 0x8b7dfb, std::uint8_t{1});
        run();
        require(clears == 0, "Scenario-disabled selection modified group");
        put(image_, 0x8b7dfb, std::uint8_t{0});
        put(options_.data(), 0x24, 1);
        run();
        require(clears == 0, "Active target mode was overridden");
        put(options_.data(), 0x24, 0);
        put(image_, 0x80ab74 + 0x1c + 8, 7);
        run();
        require(clears == 0, "Invalid array capacity modified selection");
        put(image_, 0x80ab74 + 0x1c + 8, 8);
        put(map_.data(), 0xa48, std::array<float, 16>{});
        run();
        require(clears == 0, "Singular projection modified selection");
    }

private:
    void set(int index, Point position, int type, int category, bool alive, bool visible, bool wall) {
        auto& object = object_bytes_[index];
        auto& data = unit_bytes_[index];
        auto& params = type_bytes_[index];
        put(object.data(), 0, object_table_.data());
        put(object.data(), 8, static_cast<std::uint8_t>(alive));
        put(object.data(), 0x10, static_cast<std::uint32_t>(position.x) ^ 0x63637);
        put(object.data(), 0x14, static_cast<std::uint32_t>(position.y) ^ 0x63637);
        put(object.data(), 0x20, static_cast<int>(visible));
        put(object.data(), 0x24, static_cast<int>(wall));
        put(data.data(), 0x18, params.data());
        put(params.data(), 4, type);
        put(params.data(), 0x14, category);
        objects_[index] = reinterpret_cast<std::uintptr_t>(object.data());
        units_[index] = reinterpret_cast<std::uintptr_t>(data.data());
    }

    std::uint8_t* image_;
    std::array<std::uint8_t, 0x1330> map_{};
    std::array<std::uint8_t, 0x2a4> console_{};
    std::array<std::uint8_t, 0x28> options_{};
    std::array<std::uint8_t, 3 * 0x9f0> groups_{};
    std::array<std::uintptr_t, 0x18/4 + 1> group_table_{};
    std::array<std::uintptr_t, 0xbc/4 + 1> object_table_{};
    std::array<int, 8> ends_{};
    std::array<std::uintptr_t, 8> objects_{}, units_{};
    std::array<std::array<std::uint8_t, 0x28>, 8> object_bytes_{};
    std::array<std::array<std::uint8_t, 0x1c>, 8> unit_bytes_{};
    std::array<std::array<std::uint8_t, 0x18>, 8> type_bytes_{};
};
}

int main() {
    auto* const image = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 0xaa0000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!image) return 1;
    try {
        Fixture(image).verify();
        VirtualFree(image, 0, MEM_RELEASE);
        std::cout << "PASS minimap selection candidates, native-group ABI, military fallback and guards\n";
        return 0;
    } catch (const std::exception& error) {
        VirtualFree(image, 0, MEM_RELEASE);
        std::cerr << error.what() << '\n';
        return 1;
    }
}
