#include "core/platform.hpp"
#include "game/ee2024/build.hpp"
#include "hooks/manager.hpp"
#include <windows.h>
#include <array>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace rf::multiplayer_mod_acquisition {
std::vector<HookRequest> hooks_at(std::uintptr_t);
}

namespace {
using Byte = std::uint8_t;
constexpr auto feature = "multiplayer_mod_acquisition";
constexpr auto workshop_id = 0x0123456789abcdefull;
std::array<Byte, 360> package;
std::array<Byte, 0xea00> string_data;
unsigned barriers;
unsigned subscriptions;
unsigned package_checks;
bool available;
bool dropdown;
bool correct_arguments;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template <class T>
void put(Byte* address, T value) {
    std::memcpy(address, &value, sizeof(value));
}

void jump_to(Byte* instruction, const void* target) {
    *instruction = 0xe9;
    put(instruction + 1, reinterpret_cast<std::uintptr_t>(target) - reinterpret_cast<std::uintptr_t>(instruction + 5));
}

void* __fastcall subscribe(void*, void*, std::uint64_t id, int flags) {
    ++subscriptions;
    correct_arguments &= id == workshop_id && flags == 0;
    return available ? package.data() : nullptr;
}

bool __fastcall is_dropdown(void* self, void*) {
    ++package_checks;
    correct_arguments &= self == package.data();
    return dropdown;
}

void __fastcall barrier(void*, void*, void* tag) {
    correct_arguments &= barriers < 2 && tag == string_data.data() + (barriers == 0 ? 0xe9c0 : 0xe9d4);
    ++barriers;
}

struct FreeImage {
    void operator()(Byte* image) const { VirtualFree(image, 0, MEM_RELEASE); }
};
}

int wmain(int argc, wchar_t** argv) {
    try {
        require(argc == 2, "expected path to the audited EXE");
        const auto file = rf::read_file(argv[1]);
        auto identity = rf::inspect_pe(file);
        identity.sha256 = rf::sha256(file);
        require(rf::is_ee2024(identity), "unexpected build identity");
        const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
        const auto pe = reinterpret_cast<const IMAGE_NT_HEADERS32*>(file.data() + dos->e_lfanew);
        const auto size = pe->OptionalHeader.SizeOfImage;
        const std::unique_ptr<Byte, FreeImage> allocation(static_cast<Byte*>(
            VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE)));
        auto* const image = allocation.get();
        require(image != nullptr, "fixture allocation failed");
        std::memcpy(image, file.data(), pe->OptionalHeader.SizeOfHeaders);
        const auto sections = IMAGE_FIRST_SECTION(pe);
        for (unsigned i = 0; i < pe->FileHeader.NumberOfSections; ++i)
            std::memcpy(image + sections[i].VirtualAddress, file.data() + sections[i].PointerToRawData, sections[i].SizeOfRawData);
        const auto reloc = pe->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
        const auto delta = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(image) - pe->OptionalHeader.ImageBase);
        for (std::uint32_t pos = reloc.VirtualAddress; pos < reloc.VirtualAddress + reloc.Size;) {
            const auto block = reinterpret_cast<const IMAGE_BASE_RELOCATION*>(image + pos);
            require(block->SizeOfBlock >= sizeof(*block), "invalid relocation block");
            const auto entries = reinterpret_cast<const WORD*>(block + 1);
            for (unsigned i = 0; i < (block->SizeOfBlock - sizeof(*block)) / sizeof(*entries); ++i) {
                const auto type = entries[i] >> 12;
                require(type == IMAGE_REL_BASED_ABSOLUTE || type == IMAGE_REL_BASED_HIGHLOW, "unexpected relocation");
                if (type != IMAGE_REL_BASED_HIGHLOW) continue;
                auto* address = image + block->VirtualAddress + (entries[i] & 0xfff);
                std::uint32_t value{};
                std::memcpy(&value, address, sizeof(value));
                put(address, value + delta);
            }
            pos += block->SizeOfBlock;
        }

        std::array<Byte, 0xa46> connection{};
        std::array<Byte, 24> strings{};
        std::array<Byte, 12> sentinel{};
        put(image + 0x80622c, connection.data());
        put(image + 0x806378, strings.data());
        put(strings.data() + 0x10, string_data.data());
        put(image + 0xad6760, sentinel.data());
        put(sentinel.data(), sentinel.data());
        jump_to(image + 0x1672c0, reinterpret_cast<void*>(subscribe));
        jump_to(image + 0x635c20, reinterpret_cast<void*>(is_dropdown));
        jump_to(image + 0x53a2d0, reinterpret_cast<void*>(barrier));
        FlushInstructionCache(GetCurrentProcess(), image, size);

        const auto download = reinterpret_cast<Byte(__thiscall*)(void*, Byte, int)>(image + 0x1a8820);
        const auto request = rf::multiplayer_mod_acquisition::hooks_at(reinterpret_cast<std::uintptr_t>(image));
        rf::HookManager manager(image, size);
        unsigned cases = 0;
        for (const bool patched : {false, true}) {
            if (patched) manager.install(feature, request);
            for (const auto id : {0ull, workshop_id})
                for (const bool found : {false, true})
                    for (const bool game_mod : {false, true})
                        for (const bool enabled : {false, true}) {
                            put(connection.data() + 0xa3e, id);
                            available = found;
                            dropdown = game_mod;
                            package[0x150] = enabled;
                            package[0x151] = 0;
                            subscriptions = package_checks = barriers = 0;
                            correct_arguments = true;
                            std::array<Byte, 0x30> game_mods{};
                            constexpr Byte selected = 7;
                            const bool requested = id != 0;
                            const bool accepted = requested && (!patched || (found && game_mod && enabled));
                            const Byte expected_index = accepted ? selected : 0;
                            require(download(game_mods.data(), selected, 0) == expected_index, "wrong native download result");
                            require(game_mods[0x19] == expected_index, "wrong native force_load output");
                            require(correct_arguments && subscriptions == static_cast<unsigned>(requested) && barriers == 2,
                                    "native subscribe arguments or barrier order changed");
                            const unsigned expected_checks = !requested || !found ? 0 :
                                (game_mod && (!patched || enabled) ? 2 : 1);
                            require(package_checks == expected_checks, "wrong number of native dropdown checks");
                            require(package[0x151] == (accepted && found && game_mod), "incorrect Active output");
                            ++cases;
                        }
            if (patched) manager.remove(feature);
        }
        for (const auto& hook : request)
            require(std::memcmp(image + hook.rva, hook.expected.data(), hook.expected.size()) == 0,
                    "hook removal failed to restore original instructions");
        std::cout << "PASS: " << cases << " cases of the original download/sync bodies with local call adapters\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
