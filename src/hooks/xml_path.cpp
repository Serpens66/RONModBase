#include "hooks/xml_path.hpp"
#include "core/platform.hpp"
#include "core/xml_temp.hpp"
#include "hooks/preserve_thread_state.hpp"
#include "fixes/additive_mods/generic_xml_patch.hpp"
#include "fixes/additive_mods/rules.hpp"
#include "fixes/additive_mods/xml_combination.hpp"
#include "mods/tooltip_xml.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <format>
#include <mutex>
#include <stdexcept>

namespace rf {
namespace {
namespace fs = std::filesystem;
std::atomic<XmlPathDispatch*> dispatcher{};
constexpr std::size_t max_path_length = 32766;

std::wstring logical_key(std::wstring_view path) {
    if (path.empty() || path.size() > max_path_length) return {};
    std::wstring key(path);
    for (auto& ch : key) {
        if (ch >= L'A' && ch <= L'Z') ch += L'a' - L'A';
        else if (ch == L'\\') ch = L'/';
        else if (ch < 32 || ch >= 127 || ch == L':') return {};
    }
    if (key.starts_with(L"/") || !key.ends_with(L".xml") ||
        key.find(L"//") != std::wstring::npos || key.find(L"/./") != std::wstring::npos ||
        key.find(L"/../") != std::wstring::npos || key.starts_with(L"../")) return {};
    return key;
}

std::wstring_view native_text(std::uintptr_t base, const void* value) {
    if (!value) return {};
    using ReadText = const wchar_t*(__thiscall*)(const void*);
    const auto text = reinterpret_cast<ReadText>(base + 0x61f0a0)(value);
    const auto length = *reinterpret_cast<const std::uint16_t*>(static_cast<const std::byte*>(value) + 8);
    return text ? std::wstring_view(text, length) : std::wstring_view{};
}

bool equal_path(std::wstring_view first, std::wstring_view second) noexcept {
    return first.size() == second.size() && CompareStringOrdinal(first.data(), static_cast<int>(first.size()),
        second.data(), static_cast<int>(second.size()), TRUE) == CSTR_EQUAL;
}

const fs::path& game_install_path() {
    static const auto game = fs::path(module_path()).parent_path();
    return game;
}

fs::path selected_package(std::uintptr_t base, const fs::path& game) {
    // Use the same selection routine as GameMod::load and GameMod::unload.
    using ActiveMod = const std::byte*(__thiscall*)(void*);
    const auto find = reinterpret_cast<ActiveMod>(base + 0x623c10);
    const auto package = find(reinterpret_cast<void*>(base + 0xad6760));
    if (!package || package[0x150] == std::byte{}) return {};

    struct SkyString {
        const wchar_t* text;
        char* narrow;
        std::uint32_t length;
        std::uint32_t capacity;
    };
    static_assert(sizeof(SkyString) == 16);
    const auto& directory = *reinterpret_cast<const SkyString*>(package + 0x124);
    if (!directory.text || !directory.length || directory.length >= 32767) return {};
    const fs::path path(std::wstring_view(directory.text, directory.length));
    const auto storage = *reinterpret_cast<const std::uint32_t*>(package + 0x140);
    if (storage == 7 && !path.has_parent_path() && !path.has_root_path() && path != L"." && path != L"..")
        return game / L"mods" / path;
    if (storage == 0 && path.is_absolute()) return path;
    return {};
}

bool permits_gameplay_patch(const fs::path& root) {
    const auto manifest = root / L"ronfixes-info.xml";
    return !std::filesystem::exists(manifest) ||
        additive_mods::load_mod_metadata(manifest).network_mode == additive_mods::NetworkMode::networked;
}

void assign_filename(std::uintptr_t image, void* target, const fs::path& filename) {
    if (filename.native().size() >= MAX_PATH)
        throw std::runtime_error("XML path exceeds the native filename limit");
    using Assign = void*(__thiscall*)(void*, const wchar_t*);
    reinterpret_cast<Assign>(image + 0x61dc60)(target, filename.c_str());
}

void overlay(safetyhook::Context& context) noexcept {
    const PreserveThreadState preserve;
    try {
        const auto image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        const auto target = reinterpret_cast<void*>(context.edi);
        const auto name = native_text(image, target);
        const auto current = dispatcher.load(std::memory_order_acquire);
        if (name.empty() || (current && current->exact_source(name))) return;

        const auto marker = name.find_last_of(L"/\\");
        auto filename = std::wstring(marker == name.npos ? name : name.substr(marker + 1));
        for (auto& ch : filename) if (ch >= L'A' && ch <= L'Z') ch += L'a' - L'A';
        const auto extension = filename.rfind(L".xml");
        if (extension == filename.npos || filename.substr(0, extension).ends_with(L".patch")) return;
        const auto suffix = std::wstring_view(filename).substr(extension + 4);
        if (!suffix.empty() && suffix != L".7" && suffix != L".10" && suffix != L".12" && suffix != L".16") return;

        const auto& game = game_install_path();
        const auto input = fs::path(name);
        const auto final_path = (input.is_absolute() ? input : game / input).lexically_normal();
        const auto relative = final_path.lexically_relative(game);
        auto patch_name = filename;
        patch_name.insert(extension, L".patch");
        if (relative.empty() || relative.native().starts_with(L"..") || relative.is_absolute()) {
            // Workshop replacements outside the game root still win over their adjacent patch.
            auto sidecar = final_path.parent_path() / patch_name;
            if (std::filesystem::is_regular_file(sidecar))
                runtime_event("XML patches: full Workshop XML takes precedence over its patch");
            return;
        }
        const auto stock_directory = relative.begin();
        if (stock_directory == relative.end() || equal_path(stock_directory->native(), L"mods")) {
            auto sidecar = final_path.parent_path() / patch_name;
            if (std::filesystem::is_regular_file(sidecar))
                runtime_event("XML patches: full local XML takes precedence over its patch");
            return;
        }

        if (!relative.has_parent_path() || !additive_mods::valid_xml_combination_path(relative)) return;
        const auto text_file = tooltip_xml::classify(filename);
        const bool presentation = additive_mods::is_presentation_xml_path(relative);
        const auto package = selected_package(image, game);
        fs::path patch;
        if (!package.empty()) {
            // XML::init keeps the requested suffix at EBP+0xC even if its native
            // probe found no localized stock file. Only a full mod file can supply
            // that variant. A patch still needs the actual selected stock variant.
            const auto requested = *reinterpret_cast<const wchar_t* const*>(context.ebp + 0xc);
            const auto wanted = requested ? std::wstring_view(requested) : std::wstring_view{};
            const auto directory = package / relative.parent_path();
            if ((wanted == L".7" || wanted == L".10" || wanted == L".12" || wanted == L".16") &&
                (suffix.empty() || suffix == wanted)) {
                const auto full = directory / (filename.substr(0, extension + 4) + std::wstring(wanted));
                if (fs::is_regular_file(full) && fs::is_regular_file(package / L"info.xml")) {
                    if (fs::is_regular_file(directory / (filename.substr(0, extension) + L".patch.xml" + std::wstring(wanted))))
                        runtime_event("XML patches: full localized XML takes precedence over its patch");
                    if (presentation || permits_gameplay_patch(package)) assign_filename(image, target, full);
                    return;
                }
            }
            const auto candidate = directory / patch_name;
            if (fs::is_regular_file(candidate) && fs::is_regular_file(package / L"info.xml"))
                patch = candidate;
        }
        if (patch.empty() && !(presentation && text_file)) return;
        if (!fs::is_regular_file(final_path)) return;

        const auto started = std::chrono::steady_clock::now();
        static XmlOverlayFiles working;
        fs::path output;
        bool reused = false;
        if (presentation && text_file && !text_file->patch) {
            output = working.write(tooltip_xml::prepare(final_path, patch, text_file->kind));
        } else {
            if (patch.empty() || (!presentation && !permits_gameplay_patch(package))) return;
            if (equal_path(relative.parent_path().native(), L"data") && equal_path(relative.filename().native(), L"rules.xml")) {
                const std::array patches{additive_mods::load_rule_patch(patch, patch.parent_path().parent_path().filename().wstring())};
                output = working.write(additive_mods::merge_rules(final_path, patches).xml);
            } else {
                output = working.prepare_generic(final_path, patch, reused);
            }
        }
        assign_filename(image, target, output);
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started);
        runtime_event(std::format("XML patches: {} {} in {} ms", reused ? "reused" : "prepared",
                                  utf8(relative.native()), elapsed.count()));
    } catch (const std::exception& error) {
        runtime_event(error.what());
    } catch (...) {
        runtime_event("XML patches: could not prepare native XML");
    }
}

void redirect(safetyhook::Context& context) noexcept {
    const auto current = dispatcher.load(std::memory_order_acquire);
    if (!current) return;
    const PreserveThreadState preserve;
    try {
        const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        const auto source = *reinterpret_cast<const void* const*>(context.ebp + 0xc);
        const auto target = reinterpret_cast<void*>(context.edi);
        const auto replacement = current->resolve(native_text(base, source), native_text(base, target));
        if (replacement.empty()) return;
        // The native assignment owns a copy before locale probing starts.
        using AssignText = void*(__thiscall*)(void*, const wchar_t*);
        reinterpret_cast<AssignText>(base + 0x61dc60)(target, replacement.c_str());
    } catch (...) {
        runtime_event("xml_path: could not redirect native XML filename");
    }
}

void exact_filename(safetyhook::Context& context) noexcept {
    const auto current = dispatcher.load(std::memory_order_acquire);
    if (!current || !context.eax) return;
    const PreserveThreadState preserve;
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    if (current->exact_source(native_text(base, reinterpret_cast<const void*>(context.edi)))) {
        // The displaced TEST and JZ take the original unsuffixed load path.
        context.eax = 0;
    }
}
}

std::filesystem::path active_xml_package() {
    return selected_package(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)), game_install_path());
}

XmlOverlayFiles::~XmlOverlayFiles() {
    for (const auto& file : files_) DeleteFileW(file.c_str());
    if (!directory_.empty()) RemoveDirectoryW(directory_.c_str());
}

fs::path XmlOverlayFiles::write_locked(std::string_view xml) {
    if (directory_.empty()) {
        const auto temp = fs::temp_directory_path();
        const auto owner_prefix = xml_temp::prefix(GetCurrentProcess());
        if (owner_prefix.empty()) throw std::runtime_error("Could not identify XML working directory owner");
        for (unsigned attempt = 0; attempt < 8; ++attempt) {
            auto candidate = temp / (owner_prefix + std::to_wstring(attempt));
            if (fs::create_directory(candidate)) {
                directory_ = std::move(candidate);
                break;
            }
        }
        if (directory_.empty()) throw std::runtime_error("Could not create XML working directory");
    }
    auto file = directory_ / (std::to_wstring(files_.size()) + L".xml");
    if (file.native().size() >= MAX_PATH)
        throw std::runtime_error("XML working path exceeds the native filename limit");
    files_.push_back(file);
    additive_mods::write_immutable_content(file, xml);
    return file;
}

fs::path XmlOverlayFiles::write(std::string_view xml) {
    const std::lock_guard lock(mutex_);
    return write_locked(xml);
}

fs::path XmlOverlayFiles::prepare_generic(const fs::path& base, const fs::path& patch, bool& reused) {
    reused = false;
    const auto pin = [](const fs::path& path) {
        return Handle(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    };
    // Keep both inputs stable until the parser has read the same revision we hashed.
    const auto base_input = pin(base);
    const auto patch_input = pin(patch);
    if (!base_input || !patch_input || GetFileType(base_input.get()) != FILE_TYPE_DISK ||
        GetFileType(patch_input.get()) != FILE_TYPE_DISK)
        return write(additive_mods::apply_generic_xml_patch(base, patch));

    auto revision = file_handle_sha256(base_input.get()) + file_handle_sha256(patch_input.get());
    const std::lock_guard lock(mutex_);
    const auto existing = generic_revisions_.find(revision);
    if (existing != generic_revisions_.end() && fs::is_regular_file(existing->second)) {
        reused = true;
        return existing->second;
    }
    auto output = write_locked(additive_mods::apply_generic_xml_patch(base, patch));
    generic_revisions_.insert_or_assign(std::move(revision), output);
    return output;
}

XmlPathDispatch::~XmlPathDispatch() {
    if (attached_) dispatcher.store(nullptr, std::memory_order_release);
}

bool XmlPathDispatch::subscribe(std::string_view owner, RONModBaseResolveXmlPathV1Fn resolve) {
    if (attached_ || !resolve || std::ranges::any_of(subscribers_, [owner](const auto& subscriber) {
            return subscriber.owner == owner;
        })) return false;
    subscribers_.push_back({std::string(owner), resolve});
    return true;
}

std::uint32_t XmlPathDispatch::claim(std::string_view owner, std::span<const RONModBaseXmlPathClaimV1> paths,
                                     RONModBaseXmlPathConflictV1* conflict,
                                     const std::function<std::uint32_t()>& reserve_hook) {
    using namespace std::filesystem;
    if (attached_ || owner.empty() || owner.size() >= sizeof(RONModBaseXmlPathConflictV1::owner) || paths.empty())
        return RONMODBASE_HOOK_GROUP_REFUSED;

    decltype(claims_) pending;
    for (std::size_t index = 0; index < paths.size(); ++index) {
        const auto& item = paths[index];
        if (!item.logical_path || !item.source_path) return RONMODBASE_HOOK_GROUP_REFUSED;
        const auto key = logical_key({item.logical_path, wcsnlen(item.logical_path, max_path_length + 1)});
        if (key.empty() || pending.contains(key)) return RONMODBASE_HOOK_GROUP_REFUSED;
        if (const auto found = claims_.find(key); found != claims_.end()) {
            if (conflict) {
                *conflict = {};
                conflict->candidate_index = static_cast<std::uint32_t>(index);
                found->second.owner.copy(conflict->owner, sizeof(conflict->owner) - 1);
            }
            try { runtime_event(std::format("XML claim: {} overlaps {} at {}", owner, found->second.owner, utf8(key))); }
            catch (...) {}
            return RONMODBASE_HOOK_GROUP_CONFLICT;
        }
        const auto source_length = wcsnlen(item.source_path, max_path_length + 1);
        if (!source_length || source_length > max_path_length) return RONMODBASE_HOOK_GROUP_REFUSED;
        const path source(std::wstring_view(item.source_path, source_length));
        if (!source.is_absolute() || _wcsicmp(source.extension().c_str(), L".xml") != 0)
            return RONMODBASE_HOOK_GROUP_REFUSED;
        const auto accepted = source.lexically_normal();
        Handle lock(CreateFileW(accepted.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        if (!lock || !GetFileInformationByHandle(lock.get(), &info) ||
            GetFileType(lock.get()) != FILE_TYPE_DISK ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
            (!info.nFileSizeLow && !info.nFileSizeHigh))
            return RONMODBASE_HOOK_GROUP_REFUSED;
        auto digest = file_handle_sha256(lock.get());
        if (item.expected_sha256 && digest != item.expected_sha256) return RONMODBASE_HOOK_GROUP_REFUSED;
        pending.emplace(key, Claim{std::string(owner), accepted.wstring(), std::move(digest), std::move(lock)});
    }
    const auto result = reserve_hook();
    if (result != RONMODBASE_HOOK_GROUP_OK) return result;
    claims_.merge(pending);
    return RONMODBASE_HOOK_GROUP_OK;
}

std::string XmlPathDispatch::fingerprint(std::string_view owner) const {
    std::string result;
    for (const auto& [logical, claim] : claims_) {
        if (claim.owner == owner) result += "xml-route:" + utf8(logical) + "=" + claim.digest + "\n";
    }
    return result;
}

bool XmlPathDispatch::exact_source(std::wstring_view path) const noexcept {
    return std::ranges::any_of(claims_, [path](const auto& entry) { return entry.second.source == path; });
}

void XmlPathDispatch::attach() {
    if (subscribers_.empty() && claims_.empty()) return;
    XmlPathDispatch* previous{};
    if (!dispatcher.compare_exchange_strong(previous, this, std::memory_order_release))
        throw std::logic_error("XML path dispatcher is already in use");
    attached_ = true;
}

std::wstring XmlPathDispatch::resolve(std::wstring_view logical, std::wstring_view resolved) const {
    if (logical.empty()) return {};
    std::wstring selected;
    RONModBaseXmlPathEventV1 event{sizeof(event), logical.data(), static_cast<std::uint32_t>(logical.size()),
        resolved.data(), static_cast<std::uint32_t>(resolved.size()), nullptr, nullptr};
    if (!claims_.empty()) {
        const auto route = claims_.find(logical_key(logical));
        if (route != claims_.end()) {
            selected = route->second.source;
            event.accepted_owner = route->second.owner.c_str();
            event.accepted_path = selected.c_str();
        }
    }
    for (const auto& subscriber : subscribers_) {
        const wchar_t* proposal{};
        try { proposal = subscriber.resolve(&event); }
        catch (...) {
            runtime_event("xml_path: plugin callback failed");
            continue;
        }
        if (event.accepted_owner || !proposal) continue;
        const auto length = wcsnlen(proposal, max_path_length + 1);
        if (!length || length > max_path_length) continue;
        selected.assign(proposal, length);
        event.accepted_owner = subscriber.owner.c_str();
        event.accepted_path = selected.c_str();
    }
    return selected;
}

HookRequest XmlPathDispatch::plan() {
    return {"xml_resolved_path", 0x627c8a, {0xc6, 0x45, 0xfc, 0x00, 0x8d, 0x4d, 0xd4},
            HookKind::mid_hook, reinterpret_cast<void*>(redirect), nullptr, "xml_paths", "ronmodbase"};
}

HookRequest XmlPathDispatch::overlay_plan() {
    // All locale branches converge with EDI pointing to the final XML::filename.
    return {"xml_overlay_path", 0x627d70, {0xf6, 0x47, 0x0a, 0x01, 0x8b, 0x07},
            HookKind::mid_hook, reinterpret_cast<void*>(overlay), nullptr, "xml_patches", "ronmodbase"};
}

HookRequest XmlPathDispatch::exact_plan() {
    return {"xml_exact_path", 0x627cee, {0x85, 0xc0, 0x74, 0x7e, 0x66, 0x83, 0x38, 0x00},
            HookKind::mid_hook, reinterpret_cast<void*>(exact_filename), nullptr, "xml_paths", "ronmodbase"};
}
}
