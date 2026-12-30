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
#include <set>
#include <stdexcept>

namespace rf {
namespace {
namespace fs = std::filesystem;
std::atomic<XmlPathDispatch*> dispatcher{};
std::atomic<mod_settings::FinalRules> final_rules{};
thread_local XmlProviderFrames providers;
constexpr std::size_t max_path_length = 32766;
struct CategoryTable {
    std::uint32_t id;
    std::uintptr_t rva;
    std::uint32_t count;
};

constexpr CategoryTable population_table{RONMODBASE_CATEGORY_LABEL_POPULATION, 0xa80020u, 6u};
constexpr std::array category_tables{
    CategoryTable{RONMODBASE_CATEGORY_LABEL_MAP_STYLES, 0xa7fc08u, 23u},
    population_table,
};
constexpr auto category_stride = 0x58u;
constexpr auto game_rva = 0x8061ecu;

using ConstructNativeString = void* (__thiscall *)(void*, const wchar_t*);

std::wstring logical_key(std::wstring_view path, bool texture = false) {
    if (path.empty() || path.size() > max_path_length) return {};
    std::wstring key(path);
    for (auto& ch : key) {
        if (ch >= L'A' && ch <= L'Z') ch += L'a' - L'A';
        else if (ch == L'\\') ch = L'/';
        else if (ch < 32 || ch >= 127 || ch == L':') return {};
    }
    if (key.starts_with(L"/") || !key.ends_with(texture ? L".tga" : L".xml") ||
        key.find(L"//") != std::wstring::npos || key.find(L"/./") != std::wstring::npos ||
        key.find(L"/../") != std::wstring::npos || key.starts_with(L"../")) return {};
    if (texture) {
        if (key.starts_with(L"./")) key.erase(0, 2);
        if (!key.starts_with(L"terrain art/tilesets/") || key.find_first_of(L"*?\"<>|") != std::wstring::npos)
            return {};
    }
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
        const bool provider = providers.consume(context.ebp, target);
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
        // The native locale probe has finished. Exact claims were excluded above.
        const auto resolve = provider ? nullptr : final_rules.load(std::memory_order_acquire);
        if (resolve) {
            if (const auto replacement = resolve(final_path.c_str())) {
                assign_filename(image,target,replacement);
                if (!equal_path(native_text(image,target),replacement))
                    runtime_event("virtual_xml: native assignment failed");
                return;
            }
        }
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
                    if (presentation || permits_gameplay_patch(package)) {
                        const auto replacement = resolve ? resolve(full.c_str()) : nullptr;
                        assign_filename(image, target, replacement ? fs::path(replacement) : full);
                    }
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
        providers.consume(context.ebp, target);
        const auto replacement = current->resolve(native_text(base, source), native_text(base, target));
        if (replacement.empty()) return;
        if (final_rules.load(std::memory_order_acquire)) providers.claim(context.ebp, target);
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

void bind_final_rules(mod_settings::FinalRules callback) noexcept {
    final_rules.store(callback,std::memory_order_release);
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
                                     const std::function<std::uint32_t()>& reserve_hook, bool allow_textures, ExistingRoute reuse) {
    using namespace std::filesystem;
    if (attached_ || owner.empty() || owner.size() >= sizeof(RONModBaseXmlPathConflictV1::owner) || paths.empty())
        return RONMODBASE_HOOK_GROUP_REFUSED;

    decltype(claims_) pending;
    std::set<std::wstring> seen;
    for (std::size_t index = 0; index < paths.size(); ++index) {
        const auto& item = paths[index];
        if (!item.logical_path || !item.source_path) return RONMODBASE_HOOK_GROUP_REFUSED;
        const std::wstring_view logical{item.logical_path, wcsnlen(item.logical_path, max_path_length + 1)};
        auto key = logical_key(logical);
        const bool texture = key.empty() && allow_textures;
        if (texture) key = logical_key(logical, true);
        if (key.empty() || !seen.insert(key).second) return RONMODBASE_HOOK_GROUP_REFUSED;
        const auto source_length = wcsnlen(item.source_path, max_path_length + 1);
        const path source(std::wstring_view(item.source_path, source_length));
        const auto found = claims_.find(key);
        const auto report_overlap = [&] {
            if (conflict) {
                *conflict = {};
                conflict->candidate_index = static_cast<std::uint32_t>(index);
                found->second.owner.copy(conflict->owner, sizeof(conflict->owner) - 1);
            }
            try { runtime_event(std::format("XML claim: {} overlaps {} at {}", owner, found->second.owner, utf8(key))); }
            catch (...) {}
            return RONMODBASE_HOOK_GROUP_CONFLICT;
        };
        const bool valid_source = source_length && source_length <= max_path_length && (!texture || source_length < MAX_PATH) &&
            source.is_absolute() && _wcsicmp(source.extension().c_str(), texture ? L".tga" : L".xml") == 0;
        if (found != claims_.end()) {
            const auto& active = found->second;
            if (reuse == ExistingRoute::same_pinned_source && item.expected_sha256 &&
                active.digest == item.expected_sha256 && valid_source && source.lexically_normal().native() == active.source)
                continue;
            if (reuse != ExistingRoute::same_content || !valid_source) return report_overlap();
            if (item.expected_sha256) {
                if (active.digest == item.expected_sha256) continue;
                return report_overlap();
            }
        }
        if (!valid_source) return RONMODBASE_HOOK_GROUP_REFUSED;
        const auto accepted = source.lexically_normal();
        Handle lock(CreateFileW(accepted.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        if (!lock || !GetFileInformationByHandle(lock.get(), &info) ||
            GetFileType(lock.get()) != FILE_TYPE_DISK ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
            (!info.nFileSizeLow && !info.nFileSizeHigh))
            return found == claims_.end() ? RONMODBASE_HOOK_GROUP_REFUSED : report_overlap();
        auto digest = file_handle_sha256(lock.get());
        if (found != claims_.end()) {
            if (found->second.digest == digest) continue;
            return report_overlap();
        }
        if (item.expected_sha256 && digest != item.expected_sha256) return RONMODBASE_HOOK_GROUP_REFUSED;
        pending.emplace(key, Claim{std::string(owner), accepted.wstring(), std::move(digest), std::move(lock)});
    }
    const auto result = reserve_hook();
    if (result != RONMODBASE_HOOK_GROUP_OK) return result;
    claims_.merge(pending);
    return RONMODBASE_HOOK_GROUP_OK;
}

std::uint32_t XmlPathDispatch::claim_map_label(std::string_view owner, std::uint32_t id, const wchar_t* key,
                                               const wchar_t* label, RONModBaseMapStyleLabelConflictV1* conflict,
                                               const std::function<std::uint32_t()>& reserve_hook) {
    if (conflict) *conflict = {};
    const RONModBaseCategoryLabelV1 entry{RONMODBASE_CATEGORY_LABEL_MAP_STYLES, id, key, label};
    RONModBaseCategoryLabelConflictV1 detail{};
    const auto result = claim_category_labels(owner, std::span(&entry, 1), &detail, reserve_hook);
    if (conflict) std::ranges::copy(detail.owner, conflict->owner);
    return result;
}

std::uint32_t XmlPathDispatch::claim_category_labels(std::string_view owner,
    std::span<const RONModBaseCategoryLabelV1> labels, RONModBaseCategoryLabelConflictV1* conflict,
    const std::function<std::uint32_t()>& reserve_hook) {
    constexpr std::size_t max_length = 96;
    if (attached_ || owner.empty() || owner.size() >= sizeof(RONModBaseCategoryLabelConflictV1::owner) ||
        labels.empty() || labels.size() > 29) return RONMODBASE_HOOK_GROUP_REFUSED;

    decltype(category_labels_) pending;
    for (std::size_t index = 0; index < labels.size(); ++index) {
        const auto& item = labels[index];
        const auto table = std::ranges::find(category_tables, item.table, &CategoryTable::id);
        const auto match_data = (item.match & RONMODBASE_CATEGORY_LABEL_MATCH_DATA) != 0;
        if (table == category_tables.end() || item.row >= table->count || !item.label ||
            (item.match & ~RONMODBASE_CATEGORY_LABEL_MATCH_DATA) || (!item.expected_key && !match_data))
            return RONMODBASE_HOOK_GROUP_REFUSED;
        const auto key_length = item.expected_key ? wcsnlen(item.expected_key, max_length + 1) : 0;
        const auto label_length = wcsnlen(item.label, max_length + 1);
        if ((item.expected_key && !key_length) || key_length > max_length || !label_length || label_length > max_length ||
            std::ranges::any_of(std::wstring_view(item.label, label_length), [](wchar_t ch) { return ch < L' '; }))
            return RONMODBASE_HOOK_GROUP_REFUSED;
        const auto row = std::pair{item.table, item.row};
        if (const auto earlier = category_labels_.find(row); earlier != category_labels_.end()) {
            if (conflict) {
                conflict->candidate_index = static_cast<std::uint32_t>(index);
                earlier->second.owner.copy(conflict->owner, sizeof(conflict->owner) - 1);
            }
            return RONMODBASE_HOOK_GROUP_CONFLICT;
        }

        auto key = item.expected_key ? std::wstring(item.expected_key, key_length) : std::wstring{};
        const auto data = match_data ? std::optional(item.expected_data) : std::nullopt;
        if (!pending.try_emplace(row, CategoryLabel{std::string(owner), std::move(key),
                std::wstring(item.label, label_length), data}).second)
            return RONMODBASE_HOOK_GROUP_REFUSED;
    }
    if (category_labels_.empty()) {
        const auto result = reserve_hook();
        if (result != RONMODBASE_HOOK_GROUP_OK) return result;
    }
    category_labels_.merge(pending);
    return RONMODBASE_HOOK_GROUP_OK;
}

void XmlPathDispatch::replace_category_label(safetyhook::Context& context) noexcept {
    const auto* current = dispatcher.load(std::memory_order_acquire);
    if (!current || context.ecx != context.ebp - 0x20) return;
    const auto table = std::ranges::find(category_tables, context.ebx - current->image_, &CategoryTable::rva);
    if (table == category_tables.end() || context.edi >= table->count ||
        *reinterpret_cast<const std::uint32_t*>(context.ebp + 8) != table->count) return;
    current->replace_category_argument(context, table->id, context.edi,
        *reinterpret_cast<const std::uintptr_t*>(context.ebx + 0x10));
}

void XmlPathDispatch::replace_population_summary_label(safetyhook::Context& context) noexcept {
    const auto* current = dispatcher.load(std::memory_order_acquire);
    if (!current || context.ecx != context.ebp - 0x24) return;
    const auto game = *reinterpret_cast<const std::byte* const*>(current->image_ + game_rva);
    if (!game) return;
    const auto address = current->image_ + population_table.rva;
    const auto index = std::to_integer<std::uint8_t>(game[0x31]);
    if (index >= population_table.count || *reinterpret_cast<const std::uint32_t*>(address + 4) != population_table.count)
        return;
    current->replace_category_argument(context, population_table.id, index,
        *reinterpret_cast<const std::uintptr_t*>(address + 0x10));
}

void XmlPathDispatch::replace_category_argument(safetyhook::Context& context, std::uint32_t id, std::uint32_t index,
                                               std::uintptr_t rows) const noexcept {
    const auto label = category_labels_.find({id, index});
    if (label == category_labels_.end() || !rows) return;
    const auto row = rows + index * category_stride;
    auto& argument = *reinterpret_cast<const void**>(context.esp);
    if (argument != reinterpret_cast<const void*>(row)) return;
    const auto& replacement = label->second;
    if (replacement.data && *reinterpret_cast<const std::int32_t*>(row + 0x3c) != *replacement.data) return;
    if (!replacement.key.empty()) {
        const PreserveThreadState preserve;
        if (native_text(image_, reinterpret_cast<const void*>(row + 0x14)) != replacement.key) return;
    }
    argument = replacement.native.data();
}

HookRequest XmlPathDispatch::category_label_plan() {
    // Replace only the source argument to the relocated native String assignment.
    return {"map_style_menu_label", 0x3ff14e, {0xe8, 0x5d, 0xfd, 0x21, 0x00},
            HookKind::mid_hook, reinterpret_cast<void*>(replace_category_label), nullptr,
            "map_style_labels", "ronmodbase"};
}

HookRequest XmlPathDispatch::population_summary_label_plan() {
    return {"population rule summary label", 0x193b90, {0xe8,0x1b,0xb3,0x48,0},
            HookKind::mid_hook, reinterpret_cast<void*>(replace_population_summary_label), nullptr,
            "population_summary_label", "ronmodbase"};
}

std::string XmlPathDispatch::fingerprint(std::string_view owner) const {
    std::string result;
    for (const auto& [logical, claim] : claims_) {
        if (claim.owner == owner) {
            result += logical.ends_with(L".tga") ? "tileset-texture:" : "xml-route:";
            result += utf8(logical) + "=" + claim.digest + "\n";
        }
    }
    return result;
}

bool XmlPathDispatch::exact_source(std::wstring_view path) const noexcept {
    return std::ranges::any_of(claims_, [path](const auto& entry) { return entry.second.source == path; });
}

void XmlPathDispatch::attach(std::uintptr_t image) {
    if (subscribers_.empty() && claims_.empty() && category_labels_.empty()) return;
    image_ = image ? image : reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    // The pinned host retains the immutable text for the native menu's borrowed String copies.
    const auto construct = reinterpret_cast<ConstructNativeString>(image_ + 0x61edd0);
    for (auto& [id, label] : category_labels_) construct(label.native.data(), label.text.c_str());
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

const wchar_t* XmlPathDispatch::resolve_texture(std::wstring_view base_dir, std::wstring_view name) const {
    // Match the exact BASEDIR/name pair used by the native terrain resolver.
    if (base_dir.empty() || name.empty() || name.find_first_of(L"/\\:") != name.npos) return {};
    std::wstring combined(base_dir);
    if (!combined.ends_with(L'/') && !combined.ends_with(L'\\')) combined += L'/';
    combined += name;
    const auto found = claims_.find(logical_key(combined, true));
    return found == claims_.end() ? nullptr : found->second.source.c_str();
}

void* XmlPathDispatch::original_texture_path_{};

void* __fastcall XmlPathDispatch::redirect_texture(void* tileset, void*, void* result,
                                                   const void* base_dir, const void* name) {
    if (const auto* current = dispatcher.load(std::memory_order_acquire)) {
        const auto base = current->image_;
        const wchar_t* source{};
        {
            const PreserveThreadState preserve;
            try {
                source = current->resolve_texture(native_text(base, base_dir), native_text(base, name));
            } catch (...) {
                // The original resolver still owns its fallback and error behavior.
            }
        }
        if (source) {
            // The native constructor borrows this immutable claim string.
            return reinterpret_cast<ConstructNativeString>(base + 0x61edd0)(result, source);
        }
    }
    using Native = void* (__thiscall *)(void*, void*, const void*, const void*);
    return reinterpret_cast<Native>(original_texture_path_)(tileset, result, base_dir, name);
}

HookRequest XmlPathDispatch::texture_plan() {
    return {"tileset_texture_path", 0x477d90, {0x55,0x8b,0xec,0x6a,0xff},
            HookKind::inline_hook, reinterpret_cast<void*>(redirect_texture), &original_texture_path_,
            "tileset_texture_paths", "ronmodbase"};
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
