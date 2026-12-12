#pragma once

#include "rules.hpp"
#include "core/platform.hpp"
#include <MsXml6.h>
#include <memory>

namespace rf::additive_mods::xml_nodes {
using std::filesystem::path;

template<class Interface>
struct ComRelease {
    void operator()(Interface* value) const noexcept { value->Release(); }
};

template<class Interface>
using ComPtr = std::unique_ptr<Interface, ComRelease<Interface>>;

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
    std::wstring string() const { return value_ ? std::wstring(value_, SysStringLen(value_)) : std::wstring{}; }
};

class Apartment {
    HRESULT result_ = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
public:
    Apartment() {
        if (FAILED(result_) && result_ != RPC_E_CHANGED_MODE)
            throw ContentError("Could not initialize the XML reader");
    }
    ~Apartment() { if (SUCCEEDED(result_)) CoUninitialize(); }
};

inline void require(bool condition, std::string_view message) {
    if (!condition) throw ContentError(std::string(message));
}

inline std::string location(const path& file) { return rf::utf8(file.wstring()); }

inline ComPtr<IXMLDOMDocument2> read_xml(const path& file) {
    std::error_code error;
    require(std::filesystem::is_regular_file(file, error), "Cannot read " + location(file));
    IXMLDOMDocument2* raw{};
    const auto created = CoCreateInstance(__uuidof(DOMDocument60), nullptr, CLSCTX_INPROC_SERVER,
                                           __uuidof(IXMLDOMDocument2), reinterpret_cast<void**>(&raw));
    require(SUCCEEDED(created), "MSXML 6 could not open " + location(file));
    ComPtr<IXMLDOMDocument2> doc(raw);
    VARIANT deny_dtd{};
    deny_dtd.vt = VT_BOOL;
    deny_dtd.boolVal = VARIANT_TRUE;
    require(SUCCEEDED(doc->put_async(VARIANT_FALSE)) &&
            SUCCEEDED(doc->put_validateOnParse(VARIANT_FALSE)) &&
            SUCCEEDED(doc->put_resolveExternals(VARIANT_FALSE)) &&
            SUCCEEDED(doc->setProperty(Bstr(L"ProhibitDTD").get(), deny_dtd)) &&
            SUCCEEDED(doc->put_preserveWhiteSpace(VARIANT_TRUE)), "Could not configure the XML reader");
    Bstr filename(std::filesystem::absolute(file).wstring());
    VARIANT source{};
    source.vt = VT_BSTR;
    source.bstrVal = filename.get();
    VARIANT_BOOL ok{};
    if (FAILED(doc->load(source, &ok)) || ok != VARIANT_TRUE) {
        IXMLDOMParseError* raw_issue{};
        doc->get_parseError(&raw_issue);
        ComPtr<IXMLDOMParseError> issue(raw_issue);
        Bstr reason;
        long line{};
        if (issue) {
            issue->get_reason(reason.receive());
            issue->get_line(&line);
        }
        throw ContentError(location(file) + ":" + std::to_string(line) + ": " + rf::utf8(reason.string()));
    }
    return doc;
}

inline ComPtr<IXMLDOMElement> root_of(IXMLDOMDocument2& doc) {
    IXMLDOMElement* root{};
    require(SUCCEEDED(doc.get_documentElement(&root)) && root, "Missing XML root element");
    return ComPtr<IXMLDOMElement>(root);
}

inline std::wstring node_name(IXMLDOMNode& node) {
    Bstr name;
    require(SUCCEEDED(node.get_nodeName(name.receive())), "Could not read the XML element name");
    return name.string();
}

inline std::wstring node_text(IXMLDOMNode& node) {
    Bstr text;
    require(SUCCEEDED(node.get_text(text.receive())), "Could not read XML text");
    return text.string();
}

inline bool has_text(std::wstring_view text) {
    return text.find_first_not_of(L" \t\r\n") != std::wstring_view::npos;
}

inline std::wstring attribute(IXMLDOMElement& element, std::wstring_view name) {
    struct Value {
        VARIANT data{};
        ~Value() { VariantClear(&data); }
    } value;
    require(SUCCEEDED(element.getAttribute(Bstr(name).get(), &value.data)), "Could not read XML attribute");
    if (value.data.vt != VT_BSTR || !value.data.bstrVal) return {};
    return std::wstring(value.data.bstrVal, SysStringLen(value.data.bstrVal));
}

inline std::vector<ComPtr<IXMLDOMNode>> children(IXMLDOMNode& node) {
    IXMLDOMNodeList* raw{};
    require(SUCCEEDED(node.get_childNodes(&raw)) && raw, "Could not read XML children");
    ComPtr<IXMLDOMNodeList> list(raw);
    std::vector<ComPtr<IXMLDOMNode>> result;
    for (;;) {
        IXMLDOMNode* child{};
        require(SUCCEEDED(list->nextNode(&child)), "Could not read XML child");
        if (!child) return result;
        result.emplace_back(child);
    }
}

inline std::vector<ComPtr<IXMLDOMElement>> elements(IXMLDOMNode& node, bool strict = false) {
    std::vector<ComPtr<IXMLDOMElement>> result;
    for (auto& child : children(node)) {
        DOMNodeType type{};
        require(SUCCEEDED(child->get_nodeType(&type)), "Could not read XML node type");
        if (type == NODE_ELEMENT) {
            IXMLDOMElement* element{};
            require(SUCCEEDED(child->QueryInterface(__uuidof(IXMLDOMElement), reinterpret_cast<void**>(&element))),
                    "Could not read XML element");
            result.emplace_back(element);
        } else if (strict && type != NODE_COMMENT) {
            require((type == NODE_TEXT || type == NODE_CDATA_SECTION) && !has_text(node_text(*child)),
                    "Unexpected content in rule patch");
        }
    }
    return result;
}

inline ComPtr<IXMLDOMElement> named_child(IXMLDOMNode& parent, std::wstring_view name, bool required) {
    ComPtr<IXMLDOMElement> result;
    for (auto& child : elements(parent)) {
        if (node_name(*child) != name) continue;
        require(!result, "Duplicate XML section " + rf::utf8(name));
        result = std::move(child);
    }
    require(!required || result, "Missing XML section " + rf::utf8(name));
    return result;
}

inline std::vector<std::pair<std::wstring, std::wstring>> attributes(IXMLDOMElement& element) {
    IXMLDOMNamedNodeMap* raw{};
    require(SUCCEEDED(element.get_attributes(&raw)) && raw, "Could not read XML attributes");
    ComPtr<IXMLDOMNamedNodeMap> map(raw);
    std::vector<std::pair<std::wstring, std::wstring>> result;
    for (;;) {
        IXMLDOMNode* node{};
        require(SUCCEEDED(map->nextNode(&node)), "Could not read XML attribute");
        if (!node) return result;
        ComPtr<IXMLDOMNode> owned(node);
        result.emplace_back(node_name(*owned), node_text(*owned));
    }
}

inline void set_attribute(IXMLDOMElement& element, std::wstring_view name, std::wstring_view value) {
    const Bstr key(name);
    const Bstr text(value);
    VARIANT data{};
    data.vt = VT_BSTR;
    data.bstrVal = text.get();
    require(SUCCEEDED(element.setAttribute(key.get(), data)), "Could not write XML attribute");
}

inline std::string serialize_rules(IXMLDOMDocument2& doc) {
    Bstr buffer;
    require(SUCCEEDED(doc.get_xml(buffer.receive())), "Could not serialize merged rules");
    auto xml = rf::utf8(buffer.string());
    if (xml.starts_with("<?xml")) {
        const auto end = xml.find("?>");
        require(end != std::string::npos, "Invalid XML declaration after merge");
        xml.erase(0, end + 2);
    }
    const auto first_content = xml.find_first_not_of("\r\n");
    require(first_content != std::string::npos, "Empty XML after merge");
    std::string result = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n";
    for (std::size_t n = first_content; n < xml.size(); ++n) {
        if (xml[n] == '\n' && xml[n - 1] != '\r') result += '\r';
        result += xml[n];
    }
    return result;
}

}
