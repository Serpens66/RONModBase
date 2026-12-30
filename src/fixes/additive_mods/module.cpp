#include "core/module.hpp"
#ifdef RONMODBASE_LOAD_PROBE
#include "load_probe.hpp"
#endif
#include "core/dialog_ui.hpp"
#include "core/platform.hpp"
#include "mods/runtime_observation.hpp"
#include "dialog.hpp"
#include "mods/mod_settings_dialog.hpp"
#include "mods/virtual_rules.hpp"
#include "mods/solo_rules_session.hpp"
#include "mods/virtual_cache.hpp"
#include "mods/workshop_strings.hpp"
#include "rules.hpp"
#include "xml_combination.hpp"
#include <RoNFixes/xml_paths.h>
#include <RoNFixes/feature_status.h>

#include <MsXml6.h>
#include <array>
#include <atomic>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>

namespace rf::additive_mods {
namespace {
namespace fs = std::filesystem;
RoNFixesQueryFeatureV1Fn native_query{};
bool prepare_rules_enabled{};
std::vector<std::string> native_feature_snapshot;
bool native_snapshot_available{};

constexpr std::uint32_t mod_manager = 0xad6760;
constexpr std::uint32_t game_pointer = 0x8061ec;
constexpr std::uint32_t workshop_window = 0xace1b0;
constexpr std::size_t game_current_package = 0x4b8;
constexpr std::size_t setup_flags = 0x1f24;
constexpr std::size_t setup_mods = 0x209c;
constexpr std::size_t setup_mod_combo = 0x21f0;
constexpr std::size_t combo_selection = 0x568;
constexpr std::size_t setup_solo = 2;
constexpr std::size_t mods_list_count = 0x4;
constexpr std::size_t mods_list_data = 0x10;
constexpr std::size_t mods_solo = 0x1a;
constexpr std::size_t native_mod_size = 0x50;
constexpr std::size_t game_mod_package = 0x8;
constexpr std::size_t package_directory = 0x124;
constexpr std::size_t package_location = 0x140;
constexpr std::size_t package_enabled = 0x150;
constexpr std::size_t package_active = 0x151;
constexpr std::uint32_t local_location = 7;
constexpr std::uint32_t workshop_location = 0;
using workshop_strings::combination_button;
using workshop_strings::details_button;
using workshop_strings::settings_button;
using workshop_strings::plugins_button;
constexpr auto metadata_filename = L"ronfixes-info.xml";
constexpr auto patch_filename = L"rules.patch.xml";

std::uintptr_t base{};
void* original_build_list{};
void* original_classify{};
void* original_init_mod{};
void* original_load_mod{};
void* original_unload_mod{};
void* original_pane_init{};
void* original_pane_click{};
void* original_pane_select{};
void* original_pane_list{};
thread_local bool list_for_solo{};
// Only a positive Solo decision can arm the next synchronous GameMod::load.
std::vector<mod_settings::VirtualRules> pilots;
thread_local const mod_settings::VirtualRules* selected_rules{};
thread_local mod_settings::SoloRulesSession solo;

template<class T>
T& field(void* object, std::size_t offset) {
    return *reinterpret_cast<T*>(static_cast<std::byte*>(object) + offset);
}

template<class T>
T at(std::uint32_t rva) {
    return reinterpret_cast<T>(base + rva);
}

struct SkyStringView {
    const wchar_t* text;
    char* narrow;
    std::uint32_t length;
    std::uint32_t capacity;
};
static_assert(sizeof(SkyStringView) == 16 && offsetof(SkyStringView, length) == 8);

struct NativeString {
    std::byte bytes[20];
};
static_assert(sizeof(wchar_t) == 2 && sizeof(void*) == 4);

class OwnedNativeString {
    alignas(4) NativeString value_{};
public:
    explicit OwnedNativeString(const wchar_t* text) {
        at<void*(__thiscall*)(void*, const wchar_t*, int)>(0x61f0d0)(&value_, text, 0);
    }
    ~OwnedNativeString() { at<void(__thiscall*)(void*)>(0x61cf40)(&value_); }
    OwnedNativeString(const OwnedNativeString&) = delete;
    OwnedNativeString& operator=(const OwnedNativeString&) = delete;
    const void* get() const noexcept { return &value_; }
    void assign_to(void* dst) const {
        at<void*(__thiscall*)(void*, const void*)>(0x61eeb0)(dst, &value_);
    }
};

struct PackageNode {
    const PackageNode* next;
    const PackageNode* previous;
    void* package;
};
struct PackageList {
    const PackageNode* sentinel;
    std::uint32_t count;
};
static_assert(offsetof(PackageNode, package) == 8 && offsetof(PackageList, count) == 4);

struct PreparedRules {
    void* package{};
    ModMetadata metadata;
    fs::path directory;
    fs::path file;
    bool owns_directory{};
    bool load_reported{};
    bool conflict_reported{};
    bool observation_bound{};
    std::uint32_t size{};
    // Native String holds a refcounted copy. Keep the disk snapshot available
    // for all native XML reads until GameMod::unload has completed.
    std::unique_ptr<OwnedNativeString> native_path;
    ~PreparedRules() {
        if (observation_bound) mods::forget_observed_rules(file);
        if (!file.empty()) DeleteFileW(file.c_str());
        if (owns_directory) RemoveDirectoryW(directory.c_str());
    }
};
thread_local std::unique_ptr<PreparedRules> prepared;

fs::path game_root() { return fs::path(module_path()).parent_path(); }

std::wstring_view native_text(const void* text) {
    const auto size = field<const std::uint16_t>(const_cast<void*>(text), 8);
    const auto value = at<const wchar_t*(__thiscall*)(const void*)>(0x61f0a0)(text);
    return value ? std::wstring_view(value, size) : std::wstring_view{};
}

bool equal_name(std::wstring_view lhs, std::wstring_view rhs) {
    return lhs.size() == rhs.size() &&
           CompareStringOrdinal(lhs.data(), static_cast<int>(lhs.size()), rhs.data(),
                                static_cast<int>(rhs.size()), TRUE) == CSTR_EQUAL;
}

bool has_file(void* package, unsigned category_id, const wchar_t* file) {
    const auto category = at<void*(__thiscall*)(void*, unsigned)>(0x635b40)(package, category_id);
    if (!category) return false;
    const SkyStringView key{file, nullptr, static_cast<std::uint32_t>(std::char_traits<wchar_t>::length(file)), 0};
    return at<std::uint32_t(__thiscall*)(void*, const SkyStringView*)>(0x644610)(category, &key) != UINT32_MAX;
}

bool is_partial(void* package) {
    // Only the two reserved file names together designate a rules fragment.
    // Ordinary mods may have the extended description sidecar as well.
    return package && has_file(package, 11, metadata_filename) && has_file(package, 3, patch_filename) &&
           !has_file(package, 11, L"info.xml");
}

std::optional<fs::path> package_root(void* package, const fs::path& root) {
    const auto directory = field<const SkyStringView>(package, package_directory);
    if (!directory.text || !directory.length || directory.length >= 32767) return std::nullopt;
    const fs::path path(std::wstring_view(directory.text, directory.length));
    switch (field<const std::uint32_t>(package, package_location)) {
    case local_location:
        if (path.has_parent_path() || path.filename() == L"." || path.filename() == L"..") return std::nullopt;
        return root / L"mods" / path;
    case workshop_location:
        if (path.is_absolute()) return path;
        break;
    }
    return std::nullopt;
}

HWND game_window() {
    const auto window = GetActiveWindow();
    if (window) return window;
    const auto foreground = GetForegroundWindow();
    DWORD owner{};
    GetWindowThreadProcessId(foreground, &owner);
    return owner == GetCurrentProcessId() ? foreground : nullptr;
}

void content_error(const std::exception& error) noexcept {
    runtime_event(error.what());
    dialog_ui::notice(game_window(), L"RONModBase",
        dialog_ui::text(L"Die Mod konnte nicht gelesen oder vorbereitet werden. Details stehen im Protokoll.",
                        L"The mod could not be read or prepared. See the log for details.",
                        L"Impossible de lire ou de préparer le mod. Consultez le journal pour les détails.",
                        L"Impossibile leggere o preparare il mod. Consulta il registro per i dettagli.",
                        L"No se pudo leer o preparar el mod. Consulta el registro para más detalles."),
        dialog_ui::text(L"Schließen", L"Close", L"Fermer", L"Chiudi", L"Cerrar"));
}

bool __fastcall classify(void* package, void*) {
    return reinterpret_cast<bool(__thiscall*)(void*)>(original_classify)(package) || is_partial(package);
}

int __fastcall build_list(void* mods, void*) {
    const auto previous = list_for_solo;
    list_for_solo = field<const std::uint8_t>(mods, mods_solo) != 0;
    try {
        const auto result = reinterpret_cast<int(__thiscall*)(void*)>(original_build_list)(mods);
        list_for_solo = previous;
        return result;
    } catch (...) {
        list_for_solo = previous;
        throw;
    }
}

void ensure_native_metadata_fits(const ModMetadata& metadata) {
    // SetupWin copies these strings without a destination bound even in Solo.
    // Their native UTF-8 fields are 180 and 512 bytes, including NUL.
    if (rf::utf8(metadata.name).size() >= 180 || rf::utf8(metadata.summary).size() >= 512 ||
        rf::utf8(metadata.version).size() >= 180)
        throw std::runtime_error("Mod name, version or short description exceeds the native text capacity.");
}

void fill_metadata(void* game_mod, void* package, const ModMetadata& metadata, std::uint32_t size) {
    ensure_native_metadata_fits(metadata);
    // All three Strings already exist. Allocate the temporary replacements
    // first so failed preparation cannot leave a mixed native entry.
    const OwnedNativeString name(metadata.name.c_str());
    const OwnedNativeString version(metadata.version.c_str());
    const OwnedNativeString summary(metadata.summary.c_str());
    name.assign_to(static_cast<std::byte*>(game_mod) + 0xc);
    summary.assign_to(static_cast<std::byte*>(game_mod) + 0x20);
    version.assign_to(static_cast<std::byte*>(game_mod) + 0x34);
    field<void*>(game_mod, game_mod_package) = package;
    field<std::uint32_t>(game_mod, 0x48) = UINT32_MAX;
    field<std::uint32_t>(game_mod, 0x4c) = size;
}

std::uint32_t checked_size(std::uintmax_t size) {
    if (size > std::numeric_limits<std::uint32_t>::max()) throw std::runtime_error("Mod rules are too large.");
    return static_cast<std::uint32_t>(size);
}

ModMetadata load_partial_metadata(const fs::path& directory) {
    auto metadata = load_mod_metadata(directory / metadata_filename);
    if (metadata.network_mode != NetworkMode::networked)
        throw ContentError(metadata.id + " must declare networkMode=1 for rules.patch.xml");
    return metadata;
}

int __fastcall init_mod(void* game_mod, void*, void* package) {
    if (!is_partial(package)) return reinterpret_cast<int(__thiscall*)(void*, void*)>(original_init_mod)(game_mod, package);
    constexpr int file_not_found = 6;
    try {
        if (prepared && prepared->package == package) {
            fill_metadata(game_mod, package, prepared->metadata, prepared->size);
            return 0;
        }
        if (list_for_solo && field<const std::uint8_t>(package, package_enabled)) {
            const auto root = game_root();
            if (const auto directory = package_root(package, root)) {
                const auto metadata = load_partial_metadata(*directory);
                const auto path = *directory / L"Data" / patch_filename;
                const std::array patches{load_rule_patch(path, metadata.name)};
                static_cast<void>(merge_rules(root / L"Data" / L"rules.xml", patches));
                fill_metadata(game_mod, package, metadata, checked_size(fs::file_size(path)));
                return 0;
            }
        }
    } catch (const std::exception& ex) {
        runtime_event(ex.what());
    }
    return file_not_found;
}

void* selected_for_start(void* setup) {
    // The setup callback copies this UI selection to GameInfo later, when
    // SetupWin::exec commits the Solo lobby. At the start decision the live
    // ComboBox already contains the row chosen by the player.
    const auto combo = field<void*>(setup, setup_mod_combo);
    if (!combo) return nullptr;
    const auto selected = field<const std::uint32_t>(combo, combo_selection);
    const auto mods = static_cast<std::byte*>(setup) + setup_mods;
    const auto entries = field<std::byte*>(mods, mods_list_data);
    const auto count = field<const std::uint32_t>(mods, mods_list_count);
    if (!entries || !selected || selected >= count) return nullptr;
    return field<void*>(entries + selected * native_mod_size, game_mod_package);
}

void prepare_solo_start(safetyhook::Context& context) {
    solo.reset();
    selected_rules = nullptr;
    auto* setup = reinterpret_cast<void*>(context.edi);
    if (static_cast<std::int32_t>(context.eax) <= 0 || !(field<const unsigned>(setup, setup_flags) & setup_solo)) return;
    prepared.reset();
    const auto package = selected_for_start(setup);
    try {
        const auto root = game_root();
#ifdef RONMODBASE_LOAD_PROBE
        const auto selected = package ? package_root(package, root).value_or(fs::path{}) : fs::path{};
        if (!xml_load_test::event("solo", selected.c_str())) {
            context.eax = 0;
            return;
        }
#endif
        if (package) {
            if (const auto directory = package_root(package,root); directory && fs::is_regular_file(*directory / metadata_filename)) {
                const auto metadata = load_mod_metadata(*directory / metadata_filename);
                constexpr std::string_view contract = RONMODBASE_NATIVE_DATA_REQUIREMENTS_V1_FEATURE;
                if (!metadata.native_features.empty() && (!native_query || native_query(contract.data(),
                        static_cast<std::uint32_t>(contract.size())) != RF_FEATURE_ACTIVE))
                    throw ContentError("This data package requires RONModBase contract data_native_requirements_v1; restart with a matching current Host and mod_content build.");
                require_native_features(metadata,native_feature_snapshot,native_snapshot_available);
            }
        }
        if (package && !pilots.empty()) {
            const auto directory = package_root(package,root);
            for (const auto& rules : pilots) {
                if (!directory || !equal_name(directory->lexically_normal().native(),rules.package.native())) continue;
                if (!field<const std::uint8_t>(package,package_enabled))
                    throw std::runtime_error("Virtual XML package is disabled");
                rules.verify_source();
                selected_rules = &rules;
                solo.selected = package;
                runtime_event("virtual_xml: selected Solo package " + utf8(rules.package.native()));
                break;
            }
        }
        if (!is_partial(package)) return;
        if (!prepare_rules_enabled) throw ContentError("This partial rules package needs additive_mods to materialize its XML. Complete packages only need their declared native prerequisites.");
        const auto directory = package_root(package, root);
        if (!directory || !field<const std::uint8_t>(package, package_enabled))
            throw std::runtime_error("The selected RoNFixes mod is unavailable.");
        auto next = std::make_unique<PreparedRules>();
        next->package = package;
        next->metadata = load_partial_metadata(*directory);
        ensure_native_metadata_fits(next->metadata);
        const auto fragment = *directory / L"Data" / patch_filename;
        const std::array patches{load_rule_patch(fragment, next->metadata.name)};
        const auto output = merge_rules(root / L"Data" / L"rules.xml", patches);
        const auto cache = fs::temp_directory_path();
        static std::atomic_uint sequence{};
        for (unsigned attempt = 0; attempt < 8; ++attempt) {
            next->directory = cache / (L"RoNFixes-Rules-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(sequence.fetch_add(1)));
            next->owns_directory = fs::create_directory(next->directory);
            if (next->owns_directory) break;
        }
        if (!next->owns_directory) throw std::runtime_error("Could not create the RoNFixes rules cache.");
        next->file = next->directory / L"rules.xml";
        write_immutable_content(next->file, output.xml);
        next->size = checked_size(output.xml.size());
        next->native_path = std::make_unique<OwnedNativeString>(next->file.c_str());
        // This only binds the filename. The XML success hook publishes the consumption event.
        next->observation_bound = mods::bind_observed_rules(next->file, fragment);
        prepared = std::move(next);
        runtime_event("additive_mods: prepared selected Solo rules");
    } catch (const std::exception& ex) {
        content_error(ex);
        // The displaced mov/test treats zero as a normal start veto. The
        // existing window remains open and retains the current list entry.
        context.eax = 0;
    }
}

void __fastcall load_mod(void* game_mod, void*) {
    const auto package = field<void*>(game_mod, game_mod_package);
    if (is_partial(package) && (!prepared || prepared->package != package)) {
        field<std::uint8_t>(package, package_active) = 0;
        runtime_event("additive_mods: skipped a partial mod outside prepared Solo loading");
        return;
    }
    solo.begin_load(package);
    reinterpret_cast<void(__thiscall*)(void*)>(original_load_mod)(game_mod);
    if (solo.active && !solo.routed) runtime_event("virtual_xml: not applied (no matching final rules path)");
}

void __fastcall unload_mod(void* game_mod, void*) {
    if (solo.active && solo.routed) {
        runtime_event(solo.routed == solo.parsed ? "virtual_xml: all routed reads confirmed"
                                                : "virtual_xml: missing parser confirmation");
    }
    solo.reset();
    selected_rules = nullptr;
    reinterpret_cast<void(__thiscall*)(void*)>(original_unload_mod)(game_mod);
    const auto game = *at<void**>(game_pointer);
    if (prepared && (!game || field<void*>(game, game_current_package) != prepared->package)) prepared.reset();
}

bool applies_rules_path(std::wstring_view name) {
    if (!prepared) return false;
    const auto game = *at<void**>(game_pointer);
    if (!game || field<void*>(game, game_current_package) != prepared->package ||
        !field<const std::uint8_t>(prepared->package, package_active)) return false;
    return equal_name(name, L"rules.xml") || equal_name(name, L"data\\rules.xml") ||
           equal_name(name, L"data/rules.xml");
}

void report_rules_path() {
    if (!prepared->load_reported) {
        prepared->load_reported = true;
        runtime_event("additive_mods: redirected native rules.xml to prepared Solo snapshot");
    }
}

void redirect_rules(safetyhook::Context& context) {
    if (!prepared) return;
    const auto source = field<void*>(reinterpret_cast<void*>(context.ebp), 0xc);
    if (!applies_rules_path(native_text(source))) return;
    prepared->native_path->assign_to(reinterpret_cast<void*>(context.edi));
    report_rules_path();
}

struct ComRelease {
    template<class T> void operator()(T* object) const { if (object) object->Release(); }
};
template<class T> using ComPtr = std::unique_ptr<T, ComRelease>;

class OleString {
    BSTR text_;
public:
    explicit OleString(const wchar_t* text) : text_(SysAllocString(text)) {}
    ~OleString() { SysFreeString(text_); }
    OleString(const OleString&) = delete;
    OleString& operator=(const OleString&) = delete;
    BSTR get() const { return text_; }
};

bool set_attribute(IXMLDOMElement* element, const wchar_t* name, const wchar_t* value) {
    const OleString key(name);
    const OleString text(value);
    if (!key.get() || !text.get()) return false;
    VARIANT attribute{};
    attribute.vt = VT_BSTR;
    attribute.bstrVal = text.get();
    return SUCCEEDED(element->setAttribute(key.get(), attribute));
}

ComPtr<IXMLDOMNode> find_button_xml(IXMLDOMElement* pane, const wchar_t* name) {
    const auto path = std::wstring(L"BUTTON[@name='") + name + L"']";
    const OleString query(path.c_str());
    IXMLDOMNode* raw{};
    if (query.get()) pane->selectSingleNode(query.get(), &raw);
    return ComPtr<IXMLDOMNode>(raw);
}

void fill_stock_captions(IXMLDOMElement* pane, std::string_view language) {
    for (const auto& caption : workshop_strings::captions) {
        const auto node = find_button_xml(pane, caption.id);
        if (!node) continue;
        IXMLDOMElement* raw{};
        if (FAILED(node->QueryInterface(__uuidof(IXMLDOMElement), reinterpret_cast<void**>(&raw)))) continue;
        const ComPtr<IXMLDOMElement> element(raw);
        const OleString title(L"title");
        VARIANT value{};
        const auto result = element->getAttribute(title.get(), &value);
        const auto current = value.vt == VT_BSTR && value.bstrVal
            ? std::wstring_view(value.bstrVal, SysStringLen(value.bstrVal)) : std::wstring_view{};
        // Vanilla supplies these captions as English XML literals. Custom
        // captions and the game's own dynamically drawn buttons are retained.
        if (SUCCEEDED(result) && (current.empty() || current.starts_with(L"Text needed for ") ||
                                  (language != "en" && current == caption.label.en)))
            set_attribute(element.get(), L"title", caption.label.for_language(language));
        VariantClear(&value);
    }
}

void insert_button(IXMLDOMElement* pane, const wchar_t* name, const wchar_t* label,
                   const wchar_t* left, const wchar_t* top, const wchar_t* width) {
    if (find_button_xml(pane, name)) return;
    IXMLDOMDocument* doc_raw{};
    const auto hr = pane->get_ownerDocument(&doc_raw);
    const ComPtr<IXMLDOMDocument> doc(doc_raw);
    if (FAILED(hr) || !doc) return;
    const OleString type(L"BUTTON");
    if (!type.get()) return;
    IXMLDOMElement* child_raw{};
    const auto create = doc->createElement(type.get(), &child_raw);
    const ComPtr<IXMLDOMElement> child(child_raw);
    if (FAILED(create) || !child) return;
    if (!set_attribute(child.get(), L"name", name) || !set_attribute(child.get(), L"title", label) ||
        !set_attribute(child.get(), L"left", left) || !set_attribute(child.get(), L"top", top) ||
        !set_attribute(child.get(), L"width", width) || !set_attribute(child.get(), L"height", L"25")) return;
    IXMLDOMNode* inserted{};
    pane->appendChild(child.get(), &inserted);
    const ComPtr<IXMLDOMNode> result(inserted);
}

bool show_rules_buttons{};
bool combination_available{};
std::filesystem::path settings_profile;

void refresh_buttons(void* pane, bool check_sources) noexcept;

void __fastcall pane_init(void* self, void*, void* element, void* window) {
    // The audited XMLElement carries the real IXMLDOMElement at +0x20.
    if (const auto pane = field<IXMLDOMElement*>(element, 0x20)) {
        try {
            const auto language = game_language::active_or_english();
            fill_stock_captions(pane, language);
            if (show_rules_buttons)
                insert_button(pane, combination_button, workshop_strings::combination_label.for_language(language),
                              L"588", L"77", L"192");
            if (show_rules_buttons || !settings_profile.empty())
                insert_button(pane, details_button, workshop_strings::details_label.for_language(language),
                              L"414", L"226", L"140");
            if (!settings_profile.empty()) {
                insert_button(pane, settings_button, workshop_strings::settings_label.for_language(language),
                              L"610", L"226", L"170");
                if (mod_settings::has_native_settings(settings_profile))
                    insert_button(pane, plugins_button, workshop_strings::plugins_label.for_language(language),
                                  L"590", L"1", L"190");
            }
        } catch (const std::exception& error) {
            runtime_event(error.what());
        }
    }
    reinterpret_cast<void(__thiscall*)(void*, void*, void*)>(original_pane_init)(self, element, window);
    refresh_buttons(self, true);
}

std::vector<ModSource> snapshot_sources(const fs::path& root, std::size_t limit = SIZE_MAX) {
    const auto& list = *at<const PackageList*>(mod_manager);
    std::vector<ModSource> result;
    if (!list.sentinel) return result;
    std::uint32_t visited{};
    for (auto node = list.sentinel->next; node && node != list.sentinel && visited < list.count; node = node->next) {
        ++visited;
        if (!node->package || !field<const bool>(node->package, package_enabled)) continue;
        try {
            const auto directory = package_root(node->package, root);
            if (!directory || !has_xml_combination_inputs(root, *directory)) continue;
            ModMetadata metadata{};
            metadata.name = directory->filename().wstring();
            if (is_partial(node->package)) {
                metadata = load_partial_metadata(*directory);
                ensure_native_metadata_fits(metadata);
            } else {
                try {
                    if (auto vanilla = load_vanilla_mod_metadata(*directory / L"info.xml"))
                        metadata = std::move(*vanilla);
                } catch (const std::exception& error) {
                    runtime_event(error.what());
                }
                if (has_file(node->package, 11, metadata_filename)) {
                    try {
                        auto extended = load_mod_metadata(*directory / metadata_filename);
                        if (extended.summary.empty() && extended.description.empty()) {
                            extended.summary = std::move(metadata.summary);
                            extended.description = std::move(metadata.description);
                        }
                        metadata = std::move(extended);
                    } catch (const std::exception& error) {
                        runtime_event(error.what());
                    }
                }
            }
            if (metadata.name.empty()) metadata.name = directory->filename().wstring();
            result.push_back({*directory, std::move(metadata)});
            if (result.size() == limit) break;
        } catch (const std::exception& error) {
            runtime_event(error.what());
        }
    }
    return result;
}

void* selected_package() {
    return at<void*(__thiscall*)(void*, int)>(0x2ac380)(at<void*>(workshop_window), 0);
}

std::optional<ModMetadata> selected_details(void* package, const fs::path& directory) {
    if (!package || directory.empty()) return {};
    try {
        if (has_file(package, 11, metadata_filename)) {
            auto metadata = load_mod_metadata(directory / metadata_filename);
            if (!metadata.description.empty()) return metadata;
        }
    } catch (const std::exception& error) {
        runtime_event(error.what());
    }
    try {
        auto legacy = load_vanilla_mod_metadata(directory / L"info.xml");
        if (legacy && !legacy->description.empty()) return legacy;
    } catch (const std::exception& error) {
        runtime_event(error.what());
    }
    return {};
}

void enable_button(void* pane, const wchar_t* name, bool enabled) {
    const OwnedNativeString key(name);
    if (const auto button = at<void*(__thiscall*)(void*, const void*, int*)>(0x1e110)(pane, key.get(), nullptr))
        at<void(__thiscall*)(void*, int)>(0x654110)(button, enabled ? 1 : 0);
}

void refresh_buttons(void* pane, bool check_sources) noexcept {
    try {
        const auto root = game_root();
        const auto package = selected_package();
        const auto directory = package ? package_root(package, root).value_or(fs::path{}) : fs::path{};
        if (show_rules_buttons) {
            if (check_sources) combination_available = snapshot_sources(root, 2).size() == 2;
            enable_button(pane, combination_button, combination_available);
        }
        if (show_rules_buttons || !settings_profile.empty())
            enable_button(pane, details_button, selected_details(package, directory).has_value());
        if (!settings_profile.empty())
            enable_button(pane, settings_button, mod_settings::has_package_settings(directory));
    } catch (const std::exception& error) {
        runtime_event(error.what());
    }
}

int __fastcall pane_select(void* self, void*, const void* id, int action, int index, void* row) {
    const auto result = reinterpret_cast<int(__thiscall*)(void*, const void*, int, int, void*)>(
        original_pane_select)(self, id, action, index, row);
    if (equal_name(native_text(id), L"listbox-installedmods")) refresh_buttons(self, false);
    return result;
}

void __fastcall pane_list(void* self, void*, bool keep_selection) {
    reinterpret_cast<void(__thiscall*)(void*, bool)>(original_pane_list)(self, keep_selection);
    refresh_buttons(self, true);
}

void __fastcall pane_click(void* self, void*, const void* id) {
    const auto name = native_text(id);
    if (name != combination_button && name != details_button && name != settings_button && name != plugins_button) {
        const bool changed_enabled_state = equal_name(name, L"btn-enabletoggle");
        reinterpret_cast<void(__thiscall*)(void*, const void*)>(original_pane_click)(self, id);
        // Vanilla writes Enabled directly and can return before rebuilding the list.
        if (changed_enabled_state) refresh_buttons(self, true);
        return;
    }
    try {
        const auto root = game_root();
        if (name == combination_button) {
            const auto sources = snapshot_sources(root);
            if (sources.size() >= 2) static_cast<void>(show_combination_dialog(game_window(), root, sources));
        } else if (name == plugins_button) {
            mod_settings::edit_native_settings(game_window(), root, settings_profile);
        } else {
            const auto package = selected_package();
            const auto directory = package ? package_root(package, root).value_or(fs::path{}) : fs::path{};
            if (name == settings_button) {
                if (mod_settings::has_package_settings(directory))
                    mod_settings::edit_package_settings(game_window(), root, settings_profile, directory);
            } else if (const auto details = selected_details(package, directory)) {
                show_details_dialog(game_window(), *details);
            }
        }
        refresh_buttons(self, false);
    } catch (const std::exception& error) {
        content_error(error);
    }
}
}

void bind_native_feature_query(RoNFixesQueryFeatureV1Fn query) noexcept { native_query = query; }
void bind_native_features(std::vector<std::string> accepted, bool available) { native_feature_snapshot = std::move(accepted); native_snapshot_available = available; }

ModuleCheck check(const BuildIdentity& identity) {
    if (!is_ee2024(identity)) return {Status::unsupported_build, "Unsupported additive mods build"};
    return {Status::ok, "Solo additive rule mods and Workshop mod details"};
}

void initialize_pilot(const fs::path& game, const fs::path& profile) {
    pilots = mod_settings::pilot_snapshot(game, profile);
    for (const auto& rules : pilots)
        runtime_event("virtual_xml: prepared " + rules.digest + " " + utf8(rules.package.wstring()));
}

const wchar_t* final_rules(const wchar_t* resolved) noexcept {
    if (!solo.active || !selected_rules || !resolved) return nullptr;
    try {
        const auto game = *at<void**>(game_pointer);
        const auto current = game ? field<void*>(game,game_current_package) : nullptr;
        if (!solo.owns(current) || !field<const std::uint8_t>(current,package_active) ||
            !field<const std::uint8_t>(current,package_enabled)) return nullptr;
        const auto file = selected_rules->find(resolved);
        if (!file) {
            if (equal_name(fs::path(resolved).filename().wstring(),L"rules.xml"))
                runtime_event("virtual_xml: different winner " + utf8(resolved));
            return nullptr;
        }
        ++solo.routed;
        if (selected_rules->mode == mod_settings::PilotMode::observe) {
            runtime_event("virtual_xml: observed " + utf8(resolved));
            return nullptr;
        }
        runtime_event("virtual_xml: redirected " + utf8(resolved) + " -> " + utf8(file->output->path.wstring()));
        return file->output->path.c_str();
    } catch (...) { runtime_event("virtual_xml: rejected final path"); return nullptr; }
}

void confirm_virtual_xml(const wchar_t* path) noexcept {
    if (!solo.active || !solo.routed || !path) return;
    try {
        if (!selected_rules) return;
        bool matched = false;
        for (const auto& file : selected_rules->files)
            if (equal_name(path, file.output ? file.output->path.native() : file.source.native())) {
                matched = true;
                break;
            }
        if (!matched) return;
        ++solo.parsed;
        runtime_event("virtual_xml: parsed " + utf8(path));
    } catch (...) { runtime_event("virtual_xml: invalid parser confirmation"); }
}

const wchar_t* __stdcall rules_path(const RONModBaseXmlPathEventV1* event) noexcept {
    if (!applies_rules_path({event->logical_path, event->logical_length})) return nullptr;
    if (event->accepted_owner) {
        if (!prepared->conflict_reported) {
            prepared->conflict_reported = true;
            try { runtime_event(std::string("additive_mods: rules.xml already redirected by ") + event->accepted_owner); }
            catch (...) {}
        }
        return nullptr;
    }
    report_rules_path();
    return prepared->file.c_str();
}

std::vector<HookRequest> hooks(bool with_rules, const std::filesystem::path& profile, bool shared_xml_path, bool metadata_guard) {
    prepare_rules_enabled = with_rules;
    base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    show_rules_buttons = with_rules;
    settings_profile = profile;
    std::vector<HookRequest> plan;
    if (with_rules) plan = {
        {"additive_mod_list_build", 0x1a86b0, {0x55,0x8b,0xec,0x6a,0xff}, HookKind::inline_hook,
            reinterpret_cast<void*>(build_list), &original_build_list},
        {"additive_mod_dropdown_classification", 0x635c20, {0x55,0x8b,0xec,0x6a,0xff}, HookKind::inline_hook,
            reinterpret_cast<void*>(classify), &original_classify},
        {"additive_mod_metadata", 0x1a9ad0, {0x55,0x8b,0xec,0x6a,0xff}, HookKind::inline_hook,
            reinterpret_cast<void*>(init_mod), &original_init_mod},
        {"additive_mod_prepare_start", 0x1c5d4e, {0x8b,0xf0,0x85,0xf6,0x7e,0x38}, HookKind::mid_hook,
            reinterpret_cast<void*>(prepare_solo_start)},
        {"additive_mod_load_guard", 0x1a9a60, {0x51,0x56,0x57,0x8b,0xf9}, HookKind::inline_hook,
            reinterpret_cast<void*>(load_mod), &original_load_mod},
        {"additive_mod_unload", 0x1a98b0, {0x55,0x8b,0xec,0x64,0xa1,0x00,0x00,0x00,0x00}, HookKind::inline_hook,
            reinterpret_cast<void*>(unload_mod), &original_unload_mod},
    };
    if (metadata_guard && !with_rules)
        plan.push_back({"native data prerequisites before Solo start",0x1c5d4e,{0x8b,0xf0,0x85,0xf6,0x7e,0x38},
            HookKind::mid_hook,reinterpret_cast<void*>(prepare_solo_start)});
    if (with_rules && !shared_xml_path)
        plan.push_back({"additive_rules_filename", 0x627c8a, {0xc6,0x45,0xfc,0x00,0x8d,0x4d,0xd4},
            HookKind::mid_hook, reinterpret_cast<void*>(redirect_rules)});
    if (metadata_guard && !with_rules && profile.empty()) return plan;
    plan.push_back({"additive_mod_manager_buttons", 0x2acb80, {0x55,0x8b,0xec,0x56,0x8b,0xf1}, HookKind::inline_hook,
        reinterpret_cast<void*>(pane_init), &original_pane_init});
    plan.push_back({"additive_mod_manager_click", 0x2ac620, {0x55,0x8b,0xec,0x83,0xe4,0xf8}, HookKind::inline_hook,
        reinterpret_cast<void*>(pane_click), &original_pane_click});
    plan.push_back({"additive_mod_manager_select", 0x2ad0e0, {0x55,0x8b,0xec,0x64,0xa1,0x00,0x00,0x00,0x00}, HookKind::inline_hook,
        reinterpret_cast<void*>(pane_select), &original_pane_select});
    plan.push_back({"additive_mod_manager_list", 0x2ad660, {0x55,0x8b,0xec,0x6a,0xff}, HookKind::inline_hook,
        reinterpret_cast<void*>(pane_list), &original_pane_list});
    return plan;
}
}
