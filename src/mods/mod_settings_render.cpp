#include "mod_settings_render.hpp"
#include "core/platform.hpp"
#include "fixes/additive_mods/rules.hpp"

#include <MsXml6.h>
#include <wrl/client.h>
#include <algorithm>
#include <charconv>
#include <limits>
#include <stdexcept>

namespace rf::mod_settings {
namespace {
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;
constexpr std::uintmax_t maximum_template_size = 8 * 1024 * 1024;

void require(bool condition, std::string_view message) {
    if (!condition) throw std::runtime_error(std::string(message));
}

class Apartment {
    HRESULT status_ = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
public:
    Apartment() { require(SUCCEEDED(status_) || status_ == RPC_E_CHANGED_MODE, "Could not initialize XML processing"); }
    ~Apartment() { if (SUCCEEDED(status_)) CoUninitialize(); }
};

class Bstr {
    BSTR data_{};
public:
    Bstr() = default;
    explicit Bstr(std::wstring_view text) : data_(SysAllocStringLen(text.data(), static_cast<UINT>(text.size()))) {
        if (!data_) throw std::bad_alloc();
    }
    Bstr(const Bstr&) = delete;
    Bstr& operator=(const Bstr&) = delete;
    ~Bstr() { SysFreeString(data_); }
    BSTR get() const { return data_; }
    BSTR* receive() { return &data_; }
    std::wstring_view view() const { return data_ ? std::wstring_view(data_, SysStringLen(data_)) : std::wstring_view{}; }
};

void validate_relative(const fs::path& file) {
    require(!file.empty() && !file.has_root_path(), "Expected a package-relative settings file");
    for (const auto& part : file) {
        const auto name = part.native();
        // Windows also treats a device basename with multiple extensions as reserved.
        const auto stem = name.substr(0, name.find(L'.'));
        const auto same_name = [&](std::wstring_view reserved) {
            return CompareStringOrdinal(stem.c_str(), -1, reserved.data(), static_cast<int>(reserved.size()), TRUE)
                == CSTR_EQUAL;
        };
        bool reserved = same_name(L"con") || same_name(L"nul") || same_name(L"prn") || same_name(L"aux");
        if (stem.size() == 4 && ((stem[3] >= L'0' && stem[3] <= L'9') ||
                               stem[3] == L'\u00b9' || stem[3] == L'\u00b2' || stem[3] == L'\u00b3')) {
            reserved = reserved || CompareStringOrdinal(stem.c_str(), 3, L"com", 3, TRUE) == CSTR_EQUAL ||
                       CompareStringOrdinal(stem.c_str(), 3, L"lpt", 3, TRUE) == CSTR_EQUAL;
        }
        require(!name.empty() && name.back() != L'.' && name.back() != L' ' && !reserved &&
            name.find_first_of(L":<>?\"|*") == std::wstring::npos &&
            std::ranges::none_of(name, [](wchar_t c) { return c < L' '; }),
            "Invalid path component in settings template");
    }
}
}

bool PackagePathLess::operator()(const fs::path& left, const fs::path& right) const noexcept {
    return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_LESS_THAN;
}

std::string read_package_asset(const fs::path& root, const fs::path& file, std::uintmax_t maximum_size) {
    validate_relative(file);
    auto path = fs::absolute(root);
    std::vector<Handle> directories;
    const auto lock_directory = [&] {
        Handle handle(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                  OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        require(handle && GetFileInformationByHandle(handle.get(), &info) &&
            (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
            !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT), "Settings template directory is inaccessible or redirected");
        directories.push_back(std::move(handle));
    };
    lock_directory();
    for (auto part = file.begin(); part != file.end(); ++part) {
        path /= *part;
        if (std::next(part) != file.end()) lock_directory();
    }
    Handle handle(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    LARGE_INTEGER size{};
    require(handle && GetFileType(handle.get()) == FILE_TYPE_DISK &&
        GetFileInformationByHandle(handle.get(), &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
        GetFileSizeEx(handle.get(), &size) && size.QuadPart >= 0 &&
        static_cast<std::uintmax_t>(size.QuadPart) <= maximum_size && size.QuadPart <= MAXDWORD,
        "Settings template is missing, redirected, or too large");
    std::string bytes(static_cast<std::size_t>(size.QuadPart), '\0');
    DWORD count{};
    require(ReadFile(handle.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) &&
        count == bytes.size(), "Could not read package asset");
    return bytes;
}

namespace {
struct Job {
    const Binding* binding;
    const Option* option;
    const std::string* value;
};

bool digit(wchar_t c) { return c >= L'0' && c <= L'9'; }

std::uint64_t unsigned_integer(std::wstring_view text) {
    require(!text.empty() && std::ranges::all_of(text, digit), "Expected an unsigned integer in the XML template");
    const auto bytes = rf::utf8(text);
    std::uint64_t number{};
    const auto parsed = std::from_chars(bytes.data(), bytes.data() + bytes.size(), number);
    require(parsed.ec == std::errc{} && number <= INT32_MAX, "XML template integer exceeds the supported range");
    return number;
}

std::pair<std::size_t, std::size_t> numeric_span(std::wstring_view text, bool integer_only) {
    const auto start = text.find_first_not_of(L" \t\r\n");
    require(start != text.npos, "Empty numeric XML target");
    auto end = start;
    if (text[end] == L'+' || text[end] == L'-') ++end;
    const auto first = end;
    while (end < text.size() && digit(text[end])) ++end;
    require(end > first, "XML target does not begin with a number");
    if (!integer_only && end < text.size() && text[end] == L'.') {
        const auto fraction = ++end;
        while (end < text.size() && digit(text[end])) ++end;
        require(end > fraction, "XML target has an incomplete decimal");
    }
    auto suffix = end;
    if (suffix < text.size() && text[suffix] == L'%') ++suffix;
    require(suffix == text.size() || std::wstring_view(L" \t\r\n").contains(text[suffix]),
            "XML target is not a scalar with an optional unit or comment");
    return {start, end};
}

std::wstring scale_integer(std::wstring_view source, const Job& job) {
    const auto base = unsigned_integer(source);
    require(job.option->kind != Kind::boolean && job.binding->reference != 0, "Invalid XML scale");
    const auto ticks = numeric_value(*job.option, *job.value);
    require(ticks >= 0, "XML scale must be nonnegative");
    const auto multiplier = static_cast<std::uint64_t>(ticks);
    const auto divisor = static_cast<std::uint64_t>(job.binding->reference) *
        (job.option->kind == Kind::decimal ? decimal_scale : 1);
    if (multiplier == divisor) return std::wstring(source);
    require(base == 0 || multiplier <= std::numeric_limits<std::uint64_t>::max() / base, "XML scale overflow");
    const auto product = base * multiplier;
    // The integer rounding rule gives peers identical bytes on every locale.
    const auto result = product / divisor + (product % divisor >= (divisor + 1) / 2);
    require(result <= INT32_MAX, "Scaled XML value exceeds the supported range");
    return std::to_wstring(result);
}

std::wstring scale_cost(std::wstring_view source, const Job& job) {
    std::wstring result;
    for (std::size_t pos = 0;;) {
        const auto start = pos;
        while (pos < source.size() && digit(source[pos])) ++pos;
        require(pos > start && pos < source.size() && std::wstring_view(L"ftmgko").contains(source[pos]),
                "Invalid resource cost token in XML template");
        result += scale_integer(source.substr(start, pos - start), job);
        result += source[pos++];
        if (pos == source.size()) return result;
        require(source[pos++] == L'/', "Invalid resource cost separator in XML template");
        result += L'/';
    }
}

std::wstring xml_value(std::wstring_view source, const Job& job) {
    if (job.binding->kind == BindingKind::xml_scale_cost) return scale_cost(source, job);
    require(job.option->kind != Kind::boolean, "XML numeric bindings require a number");
    const bool scale = job.binding->kind == BindingKind::xml_scale_integer;
    const auto [start, end] = numeric_span(source, scale);
    const auto value = scale ? scale_integer(source.substr(start, end - start), job)
                             : additive_mods::to_wide(*job.value);
    return std::wstring(source.substr(0, start)) + value + std::wstring(source.substr(end));
}

std::string render_xml(std::string_view bytes, std::span<const Job> jobs) {
    const Apartment com;
    ComPtr<IXMLDOMDocument2> document;
    require(SUCCEEDED(CoCreateInstance(__uuidof(DOMDocument60), nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(document.GetAddressOf()))), "MSXML 6 could not open the settings template");
    VARIANT deny_dtd{};
    deny_dtd.vt = VT_BOOL;
    deny_dtd.boolVal = VARIANT_TRUE;
    require(SUCCEEDED(document->put_async(VARIANT_FALSE)) &&
            SUCCEEDED(document->put_validateOnParse(VARIANT_FALSE)) &&
            SUCCEEDED(document->put_resolveExternals(VARIANT_FALSE)) &&
            SUCCEEDED(document->setProperty(Bstr(L"ProhibitDTD").get(), deny_dtd)) &&
            SUCCEEDED(document->put_preserveWhiteSpace(VARIANT_TRUE)), "Could not configure MSXML for settings");

    const auto original = bytes;
    const bool bom = bytes.starts_with("\xef\xbb\xbf");
    if (bom) bytes.remove_prefix(3);
    std::string_view declaration;
    if (bytes.starts_with("<?xml ")) {
        const auto end = bytes.find("?>");
        require(end != bytes.npos, "Unterminated XML declaration");
        declaration = bytes.substr(0, end + 2);
        // Accept an omitted encoding or an explicit UTF-8 declaration.
        auto encoding = declaration.find("encoding");
        if (encoding != declaration.npos) {
            encoding = declaration.find_first_not_of(" \t\r\n", encoding + 8);
            require(encoding != declaration.npos && declaration[encoding] == '=', "Invalid XML encoding declaration");
            encoding = declaration.find_first_not_of(" \t\r\n", encoding + 1);
            require(encoding != declaration.npos && declaration.size() - encoding >= 7 &&
                    (declaration[encoding] == '\'' || declaration[encoding] == '"') &&
                    declaration[encoding + 6] == declaration[encoding] &&
                    (declaration.substr(encoding + 1, 5) == "UTF-8" ||
                     declaration.substr(encoding + 1, 5) == "utf-8"),
                    "Settings XML templates must use UTF-8");
        }
    }
    VARIANT_BOOL ok{};
    require(SUCCEEDED(document->loadXML(Bstr(additive_mods::to_wide(bytes)).get(), &ok)) && ok == VARIANT_TRUE,
            "Could not parse settings XML template");

    std::vector<std::pair<ComPtr<IXMLDOMNode>, std::wstring>> changes;
    std::map<IUnknown*, ComPtr<IUnknown>> selected;
    for (const auto& job : jobs) {
        const auto& binding = *job.binding;
        require(binding.selector.starts_with(L"/") && binding.selector.size() <= 512,
                "Invalid absolute XPath for settings XML target");
        ComPtr<IXMLDOMNodeList> matches;
        require(SUCCEEDED(document->selectNodes(Bstr(binding.selector).get(), matches.GetAddressOf())) &&
                matches, "Could not select XML settings targets");
        long count{};
        require(SUCCEEDED(matches->get_length(&count)) && count > 0 && static_cast<std::size_t>(count) == binding.count,
                "XML settings selector matched a different number of targets");
        for (long i = 0; i < count; ++i) {
            ComPtr<IXMLDOMNode> node;
            require(SUCCEEDED(matches->get_item(i, node.GetAddressOf())) && node, "XML settings target is missing");
            ComPtr<IUnknown> identity;
            require(SUCCEEDED(node.As(&identity)) && selected.try_emplace(identity.Get(), identity).second,
                    "Overlapping XML settings bindings");
            DOMNodeType type{};
            require(SUCCEEDED(node->get_nodeType(&type)) && (type == NODE_ATTRIBUTE || type == NODE_ELEMENT),
                    "XML settings target must be an attribute or scalar element");
            if (type == NODE_ELEMENT) {
                ComPtr<IXMLDOMNodeList> children;
                long children_count{};
                require(SUCCEEDED(node->get_childNodes(children.GetAddressOf())) && children &&
                        SUCCEEDED(children->get_length(&children_count)) && children_count == 1,
                        "XML settings element requires a single plain text child");
                ComPtr<IXMLDOMNode> child;
                DOMNodeType child_type{};
                require(SUCCEEDED(children->get_item(0, child.GetAddressOf())) && child &&
                        SUCCEEDED(child->get_nodeType(&child_type)) && child_type == NODE_TEXT,
                        "XML settings element requires a single plain text child");
                // Edit the text child so attributes and markup remain intact.
                node = std::move(child);
            }
            Bstr source;
            require(SUCCEEDED(node->get_text(source.receive())), "Could not read XML settings target");
            auto value = xml_value(source.view(), job);
            if (value != source.view()) changes.emplace_back(std::move(node), std::move(value));
        }
    }
    if (changes.empty()) return std::string(original);
    for (const auto& [node, value] : changes)
        require(SUCCEEDED(node->put_text(Bstr(value).get())), "Could not write XML settings target");

    Bstr xml;
    require(SUCCEEDED(document->get_xml(xml.receive())), "Could not serialize rendered XML");
    auto serialized = xml.view();
    if (serialized.starts_with(L"<?xml ")) serialized.remove_prefix(serialized.find(L"?>") + 2);
    std::string result = bom ? "\xef\xbb\xbf" : "";
    result += declaration;
    bool previous_cr = false;
    for (const char c : rf::utf8(serialized)) {
        if (c == '\n' && !previous_cr) result += '\r';
        result += c;
        previous_cr = c == '\r';
    }
    return result;
}

bool script_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }
bool script_digit(char c) { return c >= '0' && c <= '9'; }
bool script_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }

std::string_view trim_script(std::string_view text) {
    while (!text.empty() && script_space(text.front())) text.remove_prefix(1);
    while (!text.empty() && script_space(text.back())) text.remove_suffix(1);
    return text;
}

std::size_t comment_at(std::string_view line, bool& block, char& quote) {
    for (std::size_t pos = 0; pos < line.size(); ++pos) {
        const char c = line[pos];
        const char next = pos + 1 < line.size() ? line[pos + 1] : '\0';
        if (block) {
            if (c == '*' && next == '/') { block = false; ++pos; }
        } else if (quote) {
            if (c == '\\' && next) ++pos;
            else if (c == quote) quote = 0;
        } else if (c == '/' && next == '*') {
            block = true;
            ++pos;
        } else if (c == '/' && next == '/') {
            return pos;
        } else if (c == '"' || c == '\'') {
            quote = c;
        }
    }
    return line.npos;
}

std::string_view bhs_literal(std::string_view prefix) {
    prefix = trim_script(prefix);
    const auto consume_word = [&](std::string_view word) {
        if (!prefix.starts_with(word) || prefix.size() == word.size() || !script_space(prefix[word.size()])) return false;
        prefix = trim_script(prefix.substr(word.size()));
        return true;
    };
    static_cast<void>(consume_word("static"));
    require(consume_word("int") && !prefix.empty() && script_alpha(prefix.front()),
            "BHS settings marker requires an int declaration with a literal");
    std::size_t end = 1;
    while (end < prefix.size() && (script_alpha(prefix[end]) || script_digit(prefix[end]))) ++end;
    prefix = trim_script(prefix.substr(end));
    require(prefix.starts_with('='), "BHS settings marker requires an initialized int");
    prefix = trim_script(prefix.substr(1));
    end = prefix.starts_with('-') || prefix.starts_with('+') ? 1 : 0;
    const auto start = end;
    while (end < prefix.size() && script_digit(prefix[end])) ++end;
    require(end > start && trim_script(prefix.substr(end)) == ";",
            "BHS settings marker must follow a single integer literal initializer");
    return prefix.substr(0, end);
}

std::string render_bhs(std::string_view source, std::span<const Job> jobs) {
    constexpr std::string_view marker = "@ron-setting";
    std::map<std::string_view, const Job*, std::less<>> expected;
    for (const auto& job : jobs) {
        require(job.option->kind == Kind::integer && expected.try_emplace(job.option->id, &job).second,
                "BHS settings bindings require distinct integer options");
    }
    std::string result;
    std::size_t written{};
    bool block = false;
    char quote = 0;
    for (std::size_t off = 0; off < source.size();) {
        auto end = source.find('\n', off);
        if (end == source.npos) end = source.size();
        auto line = source.substr(off, end - off);
        off = end < source.size() ? end + 1 : end;
        if (line.data() == source.data() && line.starts_with("\xef\xbb\xbf")) line.remove_prefix(3);
        const auto comment = comment_at(line, block, quote);
        if (comment == line.npos) continue;
        const auto directive = trim_script(line.substr(comment + 2));
        if (!directive.starts_with(marker)) continue;
        require(directive.size() > marker.size() && script_space(directive[marker.size()]), "Invalid BHS settings marker");
        const auto found = expected.find(trim_script(directive.substr(marker.size())));
        require(found != expected.end(), "BHS settings marker has no unique declared binding");
        const auto& job = *found->second;
        const auto literal = bhs_literal(line.substr(0, comment));
        require(literal == job.option->default_value,
                "BHS settings initializer does not match the declared default");
        const auto chosen = numeric_value(*job.option, *job.value);
        require(chosen >= INT32_MIN && chosen <= INT32_MAX, "BHS setting exceeds the int range");
        const auto begin = static_cast<std::size_t>(literal.data() - source.data());
        result += source.substr(written, begin - written);
        result += *job.value;
        written = begin + literal.size();
        expected.erase(found);
    }
    require(expected.empty(), "Declared BHS settings marker is missing");
    result += source.substr(written);
    return result;
}

template<class Reader>
std::vector<Artifact> render_inputs(const Manifest& manifest, const Values& values, Reader read) {
    const auto resolved = resolve(manifest, values);
    struct File { fs::path name; std::vector<Job> jobs; };
    std::map<fs::path, File, PackagePathLess> files;
    for (const auto& binding : manifest.bindings) {
        const auto option = std::ranges::find(manifest.options, binding.option, &Option::id);
        require(option != manifest.options.end(), "Settings binding references an unknown option");
        auto name = binding.file;
        name.make_preferred();
        const bool bhs = binding.kind == BindingKind::bhs_integer;
        require(name.extension() == (bhs ? L".bhs" : L".xml"), "Settings binding uses an unexpected file type");
        validate_relative(name);
        auto& file = files.try_emplace(name, File{name, {}}).first->second;
        require(file.name == name, "Inconsistent spelling of a settings output path");
        file.jobs.push_back({&binding, &*option, &resolved.at(binding.option)});
    }
    std::vector<Artifact> result;
    for (const auto& [key, file] : files) {
        static_cast<void>(key);
        const auto bytes = read(file.name);
        require(!bytes.empty() && bytes.size() <= maximum_template_size && !bytes.contains('\0'),
                "Settings template is empty, too large, or its encoding is unsupported");
        result.push_back({file.name, file.name.extension() == L".bhs" ? render_bhs(bytes, file.jobs)
                                                                      : render_xml(bytes, file.jobs)});
    }
    return result;
}
}

std::vector<Artifact> render_artifacts(const RenderRequest& request) {
    return render_inputs(request.manifest, request.values, [&](const fs::path& name) -> std::string_view {
        const auto source = request.sources.find(name);
        require(source != request.sources.end(), "Settings template is missing from package snapshot");
        return source->second;
    });
}

std::vector<Artifact> render_artifacts(const fs::path& package_root, const Manifest& manifest, const Values& values) {
    return render_inputs(manifest, values, [&](const fs::path& name) {
        return read_package_asset(package_root, name, maximum_template_size);
    });
}

}
