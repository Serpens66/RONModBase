#include "build.hpp"
#include "core/platform.hpp"
#include <windows.h>
#include <cstring>
#include <format>
#include <stdexcept>
#include <vector>
namespace rf {
template<class T> static T field(std::span<const std::uint8_t> data, std::size_t offset) {
    if (offset > data.size() || sizeof(T) > data.size() - offset) throw std::runtime_error("Truncated PE");
    T value; std::memcpy(&value, data.data()+offset, sizeof(value)); return value;
}
BuildIdentity inspect_pe(std::span<const std::uint8_t> bytes) {
    auto dos = field<IMAGE_DOS_HEADER>(bytes,0);
    if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0) throw std::runtime_error("Not a DOS/PE image");
    auto nt = static_cast<std::size_t>(dos.e_lfanew);
    if (field<DWORD>(bytes,nt) != IMAGE_NT_SIGNATURE) throw std::runtime_error("Invalid PE signature");
    auto file = field<IMAGE_FILE_HEADER>(bytes,nt+4);
    if (file.Machine != IMAGE_FILE_MACHINE_I386 || file.SizeOfOptionalHeader < sizeof(IMAGE_OPTIONAL_HEADER32)) throw std::runtime_error("Expected x86 PE32");
    auto opt = field<IMAGE_OPTIONAL_HEADER32>(bytes,nt+4+sizeof(file));
    if (opt.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC || opt.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_DEBUG) throw std::runtime_error("Missing PE32 debug directory");
    std::vector<IMAGE_SECTION_HEADER> sections;
    auto section_offset = nt+4+sizeof(file)+file.SizeOfOptionalHeader;
    for (unsigned i=0;i<file.NumberOfSections;++i) sections.push_back(field<IMAGE_SECTION_HEADER>(bytes,section_offset+i*sizeof(IMAGE_SECTION_HEADER)));
    auto offset_for = [&](DWORD rva, std::size_t length) -> std::size_t {
        if (rva < opt.SizeOfHeaders && length <= opt.SizeOfHeaders-rva && rva <= bytes.size() && length <= bytes.size()-rva) return rva;
        for (auto section : sections) {
            if (rva < section.VirtualAddress) continue;
            auto relative = rva-section.VirtualAddress;
            if (relative > section.SizeOfRawData || length > section.SizeOfRawData-relative) continue;
            auto offset = static_cast<std::size_t>(section.PointerToRawData)+relative;
            if (offset <= bytes.size() && length <= bytes.size()-offset) return offset;
        }
        throw std::runtime_error("Unmapped PE RVA");
    };
    BuildIdentity result; result.machine=file.Machine; result.image_size=opt.SizeOfImage; result.entry_rva=opt.AddressOfEntryPoint;
    if (!result.image_size || result.entry_rva >= result.image_size) throw std::runtime_error("Invalid image/entry bounds");
    const auto directory = opt.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    if (directory.Size % sizeof(IMAGE_DEBUG_DIRECTORY)) throw std::runtime_error("Invalid debug directory size");
    auto offset = offset_for(directory.VirtualAddress, directory.Size);
    for (std::size_t i=0;i<directory.Size;i+=sizeof(IMAGE_DEBUG_DIRECTORY)) {
        const auto debug = field<IMAGE_DEBUG_DIRECTORY>(bytes,offset+i);
        if (debug.Type != IMAGE_DEBUG_TYPE_CODEVIEW || debug.SizeOfData < 24) continue;
        // Cross-check the disk pointer against its RVA; do not trust only one address space.
        auto cv = offset_for(debug.AddressOfRawData,debug.SizeOfData);
        if (cv != debug.PointerToRawData || field<DWORD>(bytes,cv) != 0x53445352) continue;
        const auto guid=field<GUID>(bytes,cv+4);
        const auto identity=std::format("{:08x}-{:04x}-{:04x}-{:02x}{:02x}-{:02x}{:02x}{:02x}{:02x}{:02x}{:02x}",
            guid.Data1,guid.Data2,guid.Data3,guid.Data4[0],guid.Data4[1],guid.Data4[2],guid.Data4[3],guid.Data4[4],guid.Data4[5],guid.Data4[6],guid.Data4[7]);
        const auto age=field<DWORD>(bytes,cv+20);
        if (!result.guid.empty() && (result.guid!=identity || result.age!=age)) throw std::runtime_error("Conflicting CodeView records");
        result.guid=identity; result.age=age;
    }
    if (result.guid.empty()) throw std::runtime_error("Missing RSDS GUID/age");
    return result;
}
BuildIdentity inspect_binary(const std::filesystem::path& path) {
    auto bytes=read_file(path); auto identity=inspect_pe(bytes); identity.sha256=sha256(bytes); return identity;
}
bool is_ee2024_graphics(const BuildIdentity& identity) noexcept {
    return identity.machine == IMAGE_FILE_MACHINE_I386 && identity.age == 1
        && identity.sha256 == "d1addb9096cf9dd0f8f7d54c8f1a80f19b22e58b92c9af4089689e1500f036da"
        && identity.guid == "bd52ea04-7a13-4ba0-b95c-c7c0dce4a6f6";
}
bool is_ee2024_proxy(const BuildIdentity& identity) noexcept {
    return identity.machine == IMAGE_FILE_MACHINE_I386 && identity.age == 1
        && identity.sha256 == "ec7a6c18f03c6d7463fc3d36b7f663ec23c1477225d46b202b29756ef7554abc"
        && identity.guid == "d36f6bf3-9aa0-4388-895e-f3e8f776e191";
}
bool is_ee2024_net(const BuildIdentity& identity) noexcept {
    return identity.machine == IMAGE_FILE_MACHINE_I386 && identity.age == 1
        && identity.sha256 == "d716caafa565fbe9a914ae912b981573d14e7fa19efb73d500bbd5016de6ab60"
        && identity.guid == "51c234a4-72ac-40a1-9c6e-752f236961d7";
}
bool is_ee2024(const BuildIdentity& identity) {
    return identity.machine==IMAGE_FILE_MACHINE_I386 && (identity.sha256==ee2024_hash || identity.sha256==ee2024_laa_hash) && identity.guid==ee2024_guid && identity.age==1;
}
}
