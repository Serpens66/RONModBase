#include "mod_settings.hpp"
#include "mod_settings_paths.hpp"

#include "core/features.hpp"
#include "core/platform.hpp"
#include "fixes/additive_mods/rules.hpp"
#include <MsXml6.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <optional>
#include <stdexcept>
#include <utility>

namespace rf::mod_settings {
namespace {
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;
constexpr std::uintmax_t maximum_file_size = 256 * 1024;
constexpr std::int64_t maximum_ticks = 1'000'000'000'000;

void require(bool condition, std::string_view message) {
    if (!condition) throw std::runtime_error(std::string(message));
}

class Apartment {
    HRESULT result_ = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
public:
    Apartment() {
        require(SUCCEEDED(result_) || result_ == RPC_E_CHANGED_MODE, "Could not initialize mod settings XML");
    }
    ~Apartment() { if (SUCCEEDED(result_)) CoUninitialize(); }
};

class Bstr {
    BSTR value_{};
public:
    Bstr() = default;
    explicit Bstr(std::wstring_view value)
        : value_(SysAllocStringLen(value.data(), static_cast<UINT>(value.size()))) {
        if (!value_) throw std::bad_alloc();
    }
    ~Bstr() { SysFreeString(value_); }
    Bstr(const Bstr&) = delete;
    Bstr& operator=(const Bstr&) = delete;
    BSTR get() const { return value_; }
    BSTR* receive() { return &value_; }
    std::wstring text() const { return value_ ? std::wstring(value_, SysStringLen(value_)) : std::wstring{}; }
};

using Attributes = std::map<std::wstring, std::wstring, std::less<>>;

std::wstring node_name(IXMLDOMNode& node) {
    Bstr name;
    require(SUCCEEDED(node.get_nodeName(name.receive())), "Could not read settings XML node name");
    return name.text();
}

Attributes attributes(IXMLDOMNode& element) {
    ComPtr<IXMLDOMNamedNodeMap> list;
    require(SUCCEEDED(element.get_attributes(list.GetAddressOf())) && list,
            "Could not read settings XML attributes");
    Attributes result;
    for (;;) {
        ComPtr<IXMLDOMNode> node;
        require(SUCCEEDED(list->nextNode(node.GetAddressOf())), "Could not read settings XML attribute");
        if (!node) return result;
        Bstr value;
        require(SUCCEEDED(node->get_text(value.receive())), "Could not read settings XML attribute value");
        result.emplace(node_name(*node.Get()), value.text());
    }
}

std::wstring take(Attributes& attributes, const wchar_t* name, bool required = true) {
    auto entry = attributes.extract(name);
    if (!entry.empty()) return std::move(entry.mapped());
    require(!required, "Missing settings XML attribute " + utf8(name));
    return {};
}

template<class Visit>
void for_elements(IXMLDOMNode& parent, Visit visit) {
    ComPtr<IXMLDOMNodeList> list;
    require(SUCCEEDED(parent.get_childNodes(list.GetAddressOf())) && list,
            "Could not read settings XML children");
    for (;;) {
        ComPtr<IXMLDOMNode> node;
        require(SUCCEEDED(list->nextNode(node.GetAddressOf())), "Could not read settings XML child");
        if (!node) return;
        DOMNodeType type{};
        require(SUCCEEDED(node->get_nodeType(&type)), "Could not inspect settings XML child");
        if (type == NODE_ELEMENT) {
            visit(*node.Get());
        } else if (type != NODE_COMMENT) {
            Bstr text;
            require(type == NODE_TEXT && SUCCEEDED(node->get_text(text.receive())) &&
                text.text().find_first_not_of(L" \t\r\n") == std::wstring::npos,
                "Unexpected content in settings XML");
        }
    }
}

std::string read_settings_file(const fs::path& file, bool missing_allowed = false) {
    const auto location = utf8(file.wstring());
    rf::Handle handle(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                  OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!handle) {
        const auto error = GetLastError();
        if (missing_allowed && (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)) return {};
        throw std::runtime_error("Could not read " + location);
    }
    BY_HANDLE_FILE_INFORMATION info{};
    LARGE_INTEGER size{};
    require(GetFileType(handle.get()) == FILE_TYPE_DISK && GetFileInformationByHandle(handle.get(), &info) &&
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0 &&
            GetFileSizeEx(handle.get(), &size) && size.QuadPart > 0 &&
            static_cast<std::uintmax_t>(size.QuadPart) <= maximum_file_size,
            "Invalid settings file or size " + location);
    std::string bytes(static_cast<std::size_t>(size.QuadPart), '\0');
    DWORD read{};
    require(ReadFile(handle.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) &&
            read == bytes.size(), "Could not read all of " + location);
    return bytes;
}

// Map only resources. Discovery must never run plugin code, even for disabled mods.
std::string resource_xml(const fs::path& dll, bool probe = false) {
    struct View {
        HMODULE module;
        ~View() { if (module) FreeLibrary(module); }
    } view{LoadLibraryExW(fs::absolute(dll).c_str(), nullptr,
                          LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE)};
    if (!view.module && probe) return {};
    require(view.module != nullptr, "Cannot read plugin resources");
    const auto resource = FindResourceW(view.module, L"RONMODBASE_SETTINGS", MAKEINTRESOURCEW(10));
    if (!resource && probe) return {};
    require(resource != nullptr, "Embedded settings missing");
    if (probe) return "present";
    const auto size = SizeofResource(view.module, resource);
    require(size && size <= maximum_file_size, "Invalid embedded settings size");
    const auto data = LoadResource(view.module, resource);
    const auto bytes = data ? static_cast<const char*>(LockResource(data)) : nullptr;
    require(bytes != nullptr, "Cannot read embedded settings");
    return {bytes, size};
}

ComPtr<IXMLDOMDocument2> read_xml(const fs::path& file) {
    auto bytes = _wcsicmp(file.extension().c_str(), L".dll") == 0 ? resource_xml(file) : read_settings_file(file);
    std::string_view text(bytes);
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    require(text.find('\0') == std::string_view::npos, "Expected UTF-8 settings XML");
    ComPtr<IXMLDOMDocument2> doc;
    require(SUCCEEDED(CoCreateInstance(__uuidof(DOMDocument60), nullptr, CLSCTX_INPROC_SERVER,
        __uuidof(IXMLDOMDocument2), reinterpret_cast<void**>(doc.GetAddressOf()))), "MSXML 6 is unavailable");
    VARIANT deny{};
    deny.vt = VT_BOOL;
    deny.boolVal = VARIANT_TRUE;
    require(SUCCEEDED(doc->put_async(VARIANT_FALSE)) && SUCCEEDED(doc->put_validateOnParse(VARIANT_FALSE)) &&
            SUCCEEDED(doc->put_resolveExternals(VARIANT_FALSE)) &&
            SUCCEEDED(doc->setProperty(Bstr(L"ProhibitDTD").get(), deny)), "Could not configure settings XML");
    const Bstr xml(additive_mods::to_wide(text));
    VARIANT_BOOL ok{};
    require(SUCCEEDED(doc->loadXML(xml.get(), &ok)) && ok == VARIANT_TRUE,
            "Could not parse " + utf8(file.wstring()));
    return doc;
}

std::int64_t parse_integer(std::string_view input) {
    require(!input.empty(), "Expected an integer");
    std::int64_t number{};
    const auto parsed = std::from_chars(input.data(), input.data() + input.size(), number);
    require(parsed.ec == std::errc{} && parsed.ptr == input.data() + input.size() &&
        number >= -maximum_ticks && number <= maximum_ticks, "Invalid or oversized integer");
    return number;
}

std::int64_t parse_decimal(std::string_view input) {
    require(!input.empty(), "Expected a decimal number");
    const bool negative = input.front() == '-';
    if (negative) input.remove_prefix(1);
    const auto point = input.find('.');
    const auto whole = input.substr(0, point);
    require(!whole.empty() && whole.find_first_not_of("0123456789") == std::string_view::npos,
            "Expected digits before the decimal point");
    const auto number = parse_integer(whole);
    require(number <= maximum_ticks / decimal_scale, "Oversized decimal number");
    std::int64_t result = number * decimal_scale;
    if (point != std::string_view::npos) {
        const auto fraction = input.substr(point + 1);
        require(!fraction.empty() && fraction.size() <= 3 &&
            fraction.find_first_not_of("0123456789") == std::string_view::npos,
            "Expected one to three decimal places");
        auto digits = parse_integer(fraction);
        for (auto width = fraction.size(); width < 3; ++width) digits *= 10;
        result += digits;
    }
    require(result <= maximum_ticks, "Oversized decimal number");
    return negative ? -result : result;
}

std::int64_t parse_number(Kind kind, std::string_view input) {
    if (kind == Kind::decimal) return parse_decimal(input);
    if (kind == Kind::integer) return parse_integer(input);
    if (input == "true") return 1;
    require(input == "false", "Expected true or false");
    return 0;
}

std::string print_decimal(std::int64_t value) {
    const bool negative = value < 0;
    if (negative) value = -value;
    auto whole = (negative ? "-" : "") + std::to_string(value / decimal_scale);
    const auto remainder = value % decimal_scale;
    if (!remainder) return whole;
    auto fraction = std::to_string(decimal_scale + remainder).substr(1);
    fraction.erase(fraction.find_last_not_of('0') + 1);
    return whole + '.' + fraction;
}

Control read_control(const std::wstring& widget, Kind kind) {
    if (kind == Kind::boolean) {
        require(widget.empty() || widget == L"checkbox", "Boolean settings use a checkbox");
        return Control::checkbox;
    }
    if (widget.empty() || widget == L"number") return Control::number;
    if (widget == L"text") return Control::text;
    if (widget == L"slider") return Control::slider;
    if (widget == L"slider-number") return Control::slider_number;
    throw std::runtime_error("Unknown numeric setting widget");
}

void read_translation(IXMLDOMNode& node, Option& option) {
    require(node_name(node) == L"TEXT", "Expected localized setting TEXT");
    auto attrs = attributes(node);
    auto locale = utf8(take(attrs, L"lang"));
    constexpr std::array<std::string_view, 5> locales{"en", "de", "fr", "it", "es"};
    require(std::ranges::find(locales, locale) != locales.end(), "Unknown setting language " + locale);
    OptionText text{take(attrs, L"name", false), take(attrs, L"unit", false),
                    take(attrs, L"help", false), take(attrs, L"group", false)};
    require(attrs.empty() && text.name.size() <= 160 && text.unit.size() <= 32 &&
            text.help.size() <= 300 && text.group.size() <= 96,
            "Invalid translated setting text");
    require(option.translations.emplace(std::move(locale), std::move(text)).second, "Duplicate setting translation");
    for_elements(node, [&](IXMLDOMNode&) { throw std::runtime_error("TEXT must not contain child elements"); });
}

Option read_option(IXMLDOMNode& node, bool native) {
    auto attrs = attributes(node);
    Option result;
    result.id = utf8(take(attrs, L"id"));
    result.name = take(attrs, L"name");
    result.unit = take(attrs, L"unit", false);
    result.help = take(attrs, L"help", false);
    result.group = take(attrs, L"group", false);
    const auto type = take(attrs, L"type");
    require(valid_feature_id(result.id), "Invalid setting ID " + result.id);
    require(!result.name.empty() && result.name.size() <= 160 && result.unit.size() <= 32 &&
            result.help.size() <= 300 && result.group.size() <= 96,
            "Invalid display text for setting " + result.id);
    if (type == L"boolean") result.kind = Kind::boolean;
    else if (type == L"integer") result.kind = Kind::integer;
    else if (type == L"decimal") result.kind = Kind::decimal;
    else throw std::runtime_error("Unknown type for setting " + result.id);
    result.control = read_control(take(attrs, L"widget", false), result.kind);
    const auto scope = take(attrs, L"scope", false);
    if (scope == L"startup" || (native && scope.empty())) result.scope = Scope::startup;
    else require(scope.empty() || scope == L"match", "Invalid scope for setting " + result.id);
    require(native || result.scope == Scope::match, "Only native settings can have startup scope");
    if (attrs.contains(L"networkMode")) {
        const auto mode = take(attrs, L"networkMode");
        require(mode == L"0" || mode == L"1", "Invalid networkMode for setting " + result.id);
        result.network_mode = mode == L"1" ? additive_mods::NetworkMode::networked
                                            : additive_mods::NetworkMode::clientside;
    }
    if (attrs.contains(L"requiresFeature")) {
        result.required_feature = utf8(take(attrs, L"requiresFeature"));
        require(native && result.scope == Scope::startup && valid_feature_id(result.required_feature) &&
                result.network_mode != additive_mods::NetworkMode::clientside,
                "Invalid required feature for setting " + result.id);
    }
    if (result.kind != Kind::boolean) {
        result.minimum = parse_number(result.kind, utf8(take(attrs, L"min")));
        result.maximum = parse_number(result.kind, utf8(take(attrs, L"max")));
        result.step = parse_number(result.kind, utf8(take(attrs, L"step")));
        require(result.minimum <= result.maximum && result.step > 0,
                "Invalid bounds or step for setting " + result.id);
    }
    result.default_value = canonical_value(result, utf8(take(attrs, L"default")));
    require(attrs.empty(), "Unexpected attribute on setting " + result.id);
    for_elements(node, [&](IXMLDOMNode& child) { read_translation(child, result); });
    return result;
}

Binding read_binding(IXMLDOMNode& node) {
    auto attrs = attributes(node);
    Binding result;
    result.option = utf8(take(attrs, L"option"));
    require(valid_feature_id(result.option), "Invalid bound setting ID");
    auto filename = take(attrs, L"file");
    require(!filename.empty() && filename.size() <= 240, "Invalid binding file name");
    result.file = std::move(filename);
    const auto tag = node_name(node);
    if (tag == L"BHS") {
        result.kind = BindingKind::bhs_integer;
    } else {
        require(tag == L"XML", "Unknown setting binding type");
        const auto operation = take(attrs, L"op");
        if (operation == L"set") result.kind = BindingKind::xml_set;
        else if (operation == L"scale-integer") result.kind = BindingKind::xml_scale_integer;
        else if (operation == L"scale-cost") result.kind = BindingKind::xml_scale_cost;
        else throw std::runtime_error("Unknown XML setting binding operation");
        result.selector = take(attrs, L"selector");
        require(!result.selector.empty() && result.selector.size() <= 512,
                "Invalid XML selector in setting binding");
        if (attrs.contains(L"count")) {
            const auto count = parse_integer(utf8(take(attrs, L"count")));
            require(count >= 1 && count <= 4096, "Invalid match count in XML setting binding");
            result.count = static_cast<std::size_t>(count);
        }
        if (attrs.contains(L"reference") && result.kind != BindingKind::xml_set) {
            const auto reference = parse_integer(utf8(take(attrs, L"reference")));
            require(reference >= 1 && reference <= 1'000'000, "Invalid XML reference percentage");
            result.reference = static_cast<std::uint32_t>(reference);
        }
    }
    require(attrs.empty(), "Unexpected attribute on setting binding");
    for_elements(node, [&](IXMLDOMNode&) { throw std::runtime_error("Binding must not contain child elements"); });
    return result;
}

fs::path preset_path(const Manifest& manifest, const fs::path& directory) {
    require(additive_mods::valid_mod_id(manifest.id) && manifest.id.size() <= 80,
            "Invalid settings package ID");
    // A fixed prefix also permits package IDs such as "aux" on Windows.
    return fs::absolute(directory) / additive_mods::to_wide("package-" + manifest.id + ".ini");
}

std::wstring temporary_name() {
    GUID id{};
    std::array<wchar_t, 40> buffer{};
    require(SUCCEEDED(CoCreateGuid(&id)) && StringFromGUID2(id, buffer.data(), static_cast<int>(buffer.size())),
            "Could not allocate a mod settings temporary name");
    return std::wstring(buffer.data()) + L".tmp";
}

constexpr std::string_view preset_header = "RONMODBASE-SETTINGS-1";

std::string_view next_line(std::string_view& text) {
    const auto end = text.find('\n');
    auto line = text.substr(0, end);
    if (line.ends_with('\r')) line.remove_suffix(1);
    text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
    return line;
}

// Keep a tenth of a tick through input parsing so snapping does not round twice.
// The midpoint between any two allowed settings is representable at this scale.
constexpr std::int64_t edit_scale = 10;

struct EditableNumber {
    std::int64_t ticks;
    bool extra_fraction{};
};

std::optional<EditableNumber> parse_edit(std::string_view input, std::uint32_t kind) noexcept {
    const auto first = input.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return std::nullopt;
    input = input.substr(first, input.find_last_not_of(" \t\r\n") - first + 1);
    if (kind == RMB_SETTING_BOOLEAN) {
        if (input == "true") return EditableNumber{edit_scale};
        if (input == "false") return EditableNumber{0};
        return std::nullopt;
    }
    const bool negative = input.front() == '-';
    if (negative || input.front() == '+') input.remove_prefix(1);
    constexpr auto ceiling = (maximum_ticks + 1) * edit_scale;
    const auto precision = kind == RMB_SETTING_DECIMAL ? decimal_scale * edit_scale : edit_scale;
    std::int64_t whole = 0, fraction = 0, place = precision;
    bool after_separator = false, saw_digit = false, extra_fraction = false;
    for (const auto ch : input) {
        if (ch >= '0' && ch <= '9') {
            const auto digit = ch - '0';
            saw_digit = true;
            if (!after_separator) whole = std::min(ceiling, whole * 10 + digit);
            else {
                place /= 10;
                fraction += place * digit;
                extra_fraction |= !place && digit != 0;
            }
        } else if (kind == RMB_SETTING_DECIMAL && (ch == '.' || ch == ',') && !after_separator) {
            after_separator = true;
        } else {
            return std::nullopt;
        }
    }
    if (!saw_digit) return std::nullopt;
    const auto magnitude = std::min(ceiling, whole * precision + fraction);
    return EditableNumber{negative ? -magnitude - extra_fraction : magnitude, extra_fraction};
}

std::uint32_t normalize_setting(const RONModBaseSettingConstraintV1* bounds, const char* text,
                                std::uint32_t length, std::int64_t previous, std::int64_t* value) noexcept {
    if (!bounds || bounds->size < sizeof(*bounds) || !value || (!text && length))
        return RMB_NORMALIZE_INVALID;
    const bool boolean = bounds->kind == RMB_SETTING_BOOLEAN;
    if (!boolean && bounds->kind != RMB_SETTING_INTEGER && bounds->kind != RMB_SETTING_DECIMAL)
        return RMB_NORMALIZE_INVALID;
    const auto minimum = boolean ? 0 : bounds->minimum;
    const auto maximum = boolean ? 1 : bounds->maximum;
    const auto step = boolean ? 1 : bounds->step;
    if (minimum < -maximum_ticks || maximum > maximum_ticks || minimum > maximum ||
        step <= 0 || step > maximum_ticks || previous < minimum || previous > maximum ||
        (previous - minimum) % step)
        return RMB_NORMALIZE_INVALID;
    const auto candidate = length && length <= 4096 ? parse_edit({text, length}, bounds->kind) : std::nullopt;
    if (!candidate) {
        *value = previous;
        return RMB_NORMALIZE_RESTORED;
    }
    const auto last_step = (maximum - minimum) / step;
    const auto offset = std::clamp(candidate->ticks - minimum * edit_scale,
                                  std::int64_t{0}, last_step * step * edit_scale);
    const auto index = (offset + step * edit_scale / 2) / (step * edit_scale);
    *value = minimum + index * step;
    return candidate->ticks == *value * edit_scale && !candidate->extra_fraction
        ? RMB_NORMALIZE_OK : RMB_NORMALIZE_ADJUSTED;
}
}

fs::path definition_source(const fs::path& external, const fs::path& dll) {
    wchar_t mode[2]{};
    const bool developer = GetEnvironmentVariableW(L"RONMODBASE_SETTINGS_DEV", mode, 2) == 1 && mode[0] == L'1';
    if (developer && fs::is_regular_file(external)) return external;
    return !resource_xml(dll, true).empty() ? dll : external;
}

fs::path native_source(const fs::path& profile, std::string_view plugin, const fs::path& dll) {
    return definition_source(native_manifest(profile, plugin), dll);
}

Manifest load_manifest(const fs::path& file) {
    Apartment apartment;
    auto doc = read_xml(file);
    ComPtr<IXMLDOMElement> root;
    require(SUCCEEDED(doc->get_documentElement(root.GetAddressOf())) && root && node_name(*root.Get()) == L"SETTINGS",
            "Expected SETTINGS root");
    auto attrs = attributes(*root.Get());
    require(take(attrs, L"format") == L"1", "Unsupported settings manifest format");
    Manifest result;
    result.id = utf8(take(attrs, L"id"));
    result.plugin = utf8(take(attrs, L"plugin", false));
    require(additive_mods::valid_mod_id(result.id) && result.id.size() <= 80, "Invalid settings package ID");
    require(result.plugin.empty() || valid_feature_id(result.plugin), "Invalid settings plugin owner ID");
    require(attrs.empty(), "Unexpected attribute on SETTINGS");
    bool bindings{};
    for_elements(*root.Get(), [&](IXMLDOMNode& element) {
        const auto name = node_name(element);
        if (name == L"BINDINGS") {
            require(!bindings && attributes(element).empty(), "Invalid or repeated BINDINGS section");
            bindings = true;
            for_elements(element, [&](IXMLDOMNode& binding) {
                require(result.bindings.size() < 128, "Too many settings bindings");
                result.bindings.push_back(read_binding(binding));
            });
            require(!result.bindings.empty(), "Empty BINDINGS section");
            return;
        }
        require(name == L"OPTION" && result.options.size() < 512, "Unexpected or too many settings");
        auto option = read_option(element, !result.plugin.empty());
        require(std::ranges::none_of(result.options, [&](const Option& other) { return other.id == option.id; }),
                "Duplicate setting ID " + option.id);
        result.options.push_back(std::move(option));
    });
    require(!result.options.empty(), "A settings manifest must declare at least one option");
    for (const auto& binding : result.bindings) {
        const auto option = std::ranges::find(result.options, binding.option, &Option::id);
        require(option != result.options.end() && option->scope == Scope::match,
                "Binding references an unknown or non-match option " + binding.option);
    }
    return result;
}

std::int64_t numeric_value(const Option& option, std::string_view input) {
    const auto value = parse_number(option.kind, input);
    if (option.kind != Kind::boolean) {
        require(option.step > 0 && option.step <= maximum_ticks &&
            option.minimum >= -maximum_ticks && option.maximum <= maximum_ticks &&
            value >= option.minimum && value <= option.maximum && (value - option.minimum) % option.step == 0,
            "Value outside bounds or off step for setting " + option.id);
    }
    return value;
}

std::string canonical_value(const Option& option, std::string_view input) {
    return value_text(option.kind, numeric_value(option, input));
}

std::string value_text(Kind kind, std::int64_t value) {
    if (kind == Kind::boolean) return value ? "true" : "false";
    if (kind == Kind::decimal) return print_decimal(value);
    return std::to_string(value);
}

std::string canonical_ticks(const Option& option, std::int64_t value) {
    require(value >= -maximum_ticks && value <= maximum_ticks &&
            (option.kind != Kind::boolean || value == 0 || value == 1),
            "Invalid typed value for setting " + option.id);
    return canonical_value(option, value_text(option.kind, value));
}

bool valid_widget_constraint(const RONModBaseSettingConstraintV1& constraint, std::int64_t value) noexcept {
    std::int64_t restored{};
    return normalize_setting(&constraint, nullptr, 0, value, &restored) == RMB_NORMALIZE_RESTORED;
}

std::string normalize_edit(const Option& option, std::string_view input, std::string_view previous) {
    const std::uint32_t kind = option.kind == Kind::boolean ? RMB_SETTING_BOOLEAN :
                               option.kind == Kind::integer ? RMB_SETTING_INTEGER : RMB_SETTING_DECIMAL;
    const RONModBaseSettingConstraintV1 bounds{sizeof(bounds), kind, option.minimum, option.maximum, option.step};
    auto value = numeric_value(option, previous);
    if (input.size() <= 4096)
        normalize_setting(&bounds, input.data(), static_cast<std::uint32_t>(input.size()), value, &value);
    return value_text(option.kind, value);
}

OptionText display_text(const Option& option, std::string_view language) {
    OptionText result{option.name, option.unit, option.help, option.group};
    const auto translation = option.translations.find(language);
    if (translation != option.translations.end()) {
        const auto& text = translation->second;
        if (!text.name.empty()) result.name = text.name;
        if (!text.unit.empty()) result.unit = text.unit;
        if (!text.help.empty()) result.help = text.help;
        if (!text.group.empty()) result.group = text.group;
    }
    return result;
}

Values resolve(const Manifest& manifest, const Values& overrides) {
    Values result;
    for (const auto& option : manifest.options) result.emplace(option.id, option.default_value);
    for (const auto& [id, input] : overrides) {
        const auto option = std::ranges::find(manifest.options, id, &Option::id);
        require(option != manifest.options.end(), "Unknown setting " + id);
        result.at(id) = canonical_value(*option, input);
    }
    return result;
}

extern "C" std::uint32_t __stdcall RoNModBaseNormalizeSettingV1(
    const RONModBaseSettingConstraintV1* constraint, const char* text, std::uint32_t length,
    std::int64_t previous, std::int64_t* value) noexcept {
    return rf::mod_settings::normalize_setting(constraint, text, length, previous, value);
}

Values load_preset(const Manifest& manifest, const fs::path& directory) {
    const auto file = preset_path(manifest, directory);
    const auto raw = read_settings_file(file, true);
    if (raw.empty()) return resolve(manifest);
    std::string_view rest(raw);
    require(next_line(rest) == preset_header, "Unsupported mod settings preset");
    Values overrides;
    while (!rest.empty()) {
        const auto line = next_line(rest);
        const auto equals = line.find('=');
        require(equals != std::string_view::npos && equals > 0 &&
            overrides.emplace(line.substr(0, equals), line.substr(equals + 1)).second,
            "Invalid or duplicate setting in preset");
    }
    return resolve(manifest, overrides);
}

void save_preset(const Manifest& manifest, const fs::path& directory, const Values& values) {
    const auto resolved = resolve(manifest, values);
    std::string content = std::string(preset_header) + "\r\n";
    for (const auto& option : manifest.options) {
        const auto& text = resolved.at(option.id);
        if (text != option.default_value) content += option.id + '=' + text + "\r\n";
    }

    const auto destination = preset_path(manifest, directory);
    fs::create_directories(destination.parent_path());
    const auto temporary = destination.parent_path() / temporary_name();
    rf::Handle write(CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    require(static_cast<bool>(write), "Could not create mod settings preset");
    DWORD written{};
    const auto length = static_cast<DWORD>(content.size());
    const bool success = WriteFile(write.get(), content.data(), length, &written, nullptr) &&
        written == length && FlushFileBuffers(write.get());
    write = {};
    if (success && MoveFileExW(temporary.c_str(), destination.c_str(),
                               MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return;
    DeleteFileW(temporary.c_str());
    throw std::runtime_error("Could not save mod settings preset");
}

}
