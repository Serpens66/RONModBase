#include "game/ee2024/smoke_underlay.hpp"

#include <cstring>

namespace rf::smoke_underlay {
namespace {

constexpr char feature[] = "smoke_underlay_guard";
constexpr std::uintptr_t vertex_count_rva = 0xad13cc;
constexpr std::uintptr_t face_count_rva = 0xad14ec;
constexpr std::uint32_t next_batch = 0x4ddaf5;
constexpr unsigned categories = 3;
constexpr unsigned stride = 28;
constexpr int vertex_limit = 8000;
std::uintptr_t image;

void check_batch(safetyhook::Context& context) noexcept {
    // EDI is the native category index. Use the same skip as an empty batch.
    // Leaving the arrays intact also preserves them for a redraw of this frame.
    if (context.edi >= categories) return;
    const auto* count = reinterpret_cast<const int*>(image + vertex_count_rva + context.edi * stride);
    if (*count > vertex_limit)
        context.eip = image + next_batch;
}

}

std::array<HookRequest, 3> plans(std::uintptr_t base) {
    image = base;
    const auto faces = base + face_count_rva;
    std::vector<std::uint8_t> face_check{0x83, 0x3c, 0x9d, 0, 0, 0, 0, 0, 0x0f, 0x84, 0xd0, 0x01, 0, 0};
    std::memcpy(face_check.data() + 3, &faces, sizeof(faces));
    return {{
        {"check_smoke_underlay_vertices", 0x4dd90e, {0x8d, 0x1c, 0xfd, 0, 0, 0, 0, 0x2b, 0xdf},
         HookKind::mid_hook, reinterpret_cast<void*>(check_batch), nullptr, feature, "ronmodbase"},
        {"smoke_underlay_face_check", 0x4dd917, std::move(face_check),
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
        {"smoke_underlay_next_batch", next_batch, {0x47, 0x83, 0xff, 3, 0x0f, 0x8c, 1, 0xfe, 0xff, 0xff},
         HookKind::guard, nullptr, nullptr, feature, "ronmodbase"},
    }};
}

}
