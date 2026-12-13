#include "generic_xml_patch.hpp"
#include "xml_nodes.hpp"

#include <algorithm>

namespace rf::additive_mods {
namespace {
using namespace xml_nodes;

DOMNodeType type_of(IXMLDOMNode& node) {
    DOMNodeType type{};
    require(SUCCEEDED(node.get_nodeType(&type)), "Cannot identify generic XML patch node");
    return type;
}

std::wstring xml_of(IXMLDOMNode& node) {
    Bstr text;
    require(SUCCEEDED(node.get_xml(text.receive())), "Cannot serialize generic XML patch node");
    return text.string();
}

ComPtr<IXMLDOMNode> parent_of(IXMLDOMNode& node) {
    IXMLDOMNode* parent{};
    const auto status = type_of(node) == NODE_ATTRIBUTE
        ? node.selectSingleNode(Bstr(L"..").get(), &parent)
        : node.get_parentNode(&parent);
    require(SUCCEEDED(status), "Cannot find generic XML patch parent");
    return ComPtr<IXMLDOMNode>(parent);
}

std::wstring path_of(IXMLDOMNode& node, unsigned depth = 0) {
    require(depth < 100, "Generic XML patch selector is nested too deeply");
    const auto type = type_of(node);
    if (type == NODE_DOCUMENT) return {};
    auto parent = parent_of(node);
    require(parent != nullptr, "Generic XML patch target has no parent");
    auto result = path_of(*parent, depth + 1);
    auto name = node_name(node);
    if (type == NODE_ATTRIBUTE) return result + L"/@" + name;

    unsigned position = 1;
    IXMLDOMNode* previous{};
    require(SUCCEEDED(node.get_previousSibling(&previous)), "Cannot find generic XML patch position");
    while (previous) {
        ComPtr<IXMLDOMNode> sibling(previous);
        if (type_of(*sibling) == type && node_name(*sibling) == name) ++position;
        previous = nullptr;
        require(SUCCEEDED(sibling->get_previousSibling(&previous)), "Cannot find generic XML patch position");
    }
    return result + L"/" + name + L"[" + std::to_wstring(position) + L"]";
}

ComPtr<IXMLDOMElement> as_element(IXMLDOMNode& node) {
    IXMLDOMElement* result{};
    require(SUCCEEDED(node.QueryInterface(__uuidof(IXMLDOMElement), reinterpret_cast<void**>(&result))) && result,
            "Generic XML patch operation requires an element");
    return ComPtr<IXMLDOMElement>(result);
}

ComPtr<IXMLDOMNode> find_target(IXMLDOMDocument2& document, const std::wstring& selector) {
    require(selector.starts_with(L"/") && selector.size() <= 4096,
            "Generic XML patch requires an absolute XPath of at most 4096 characters");
    IXMLDOMNodeList* raw{};
    const auto status = document.selectNodes(Bstr(selector).get(), &raw);
    const ComPtr<IXMLDOMNodeList> matches(raw);
    long count{};
    require(SUCCEEDED(status) && matches && SUCCEEDED(matches->get_length(&count)) && count == 1,
            "Generic XML patch XPath must select exactly one node: " + rf::utf8(selector));
    IXMLDOMNode* node{};
    require(SUCCEEDED(matches->get_item(0, &node)) && node, "Cannot read generic XML patch target");
    return ComPtr<IXMLDOMNode>(node);
}

GenericXmlEditKind parse_kind(std::wstring_view name) {
    if (name == L"SET") return GenericXmlEditKind::set;
    if (name == L"APPEND") return GenericXmlEditKind::append;
    if (name == L"REPLACE") return GenericXmlEditKind::replace;
    if (name == L"REMOVE") return GenericXmlEditKind::remove;
    throw ContentError("Unknown generic XML patch operation: " + rf::utf8(name));
}

std::wstring append_identity(IXMLDOMElement& node) {
    for (const auto key : {L"name", L"NAME", L"id", L"ID", L"key", L"KEY"}) {
        if (auto value = attribute(node, key); !value.empty()) return node_name(node) + L"/@" + key + L"=" + value;
    }
    if (auto hash = attribute(node, L"hash"); !hash.empty())
        return node_name(node) + L"/@hash=" + hash + L"/@hash_i=" + attribute(node, L"hash_i");
    return xml_of(node);
}

struct SelectedEdit {
    GenericXmlEdit info;
    ComPtr<IXMLDOMNode> target;
    ComPtr<IXMLDOMElement> payload;
    std::wstring attribute_name;
};

SelectedEdit read_edit(IXMLDOMDocument2& base, IXMLDOMElement& operation) {
    using enum GenericXmlEditKind;
    SelectedEdit edit;
    auto& info = edit.info;
    info.kind = parse_kind(node_name(operation));
    info.label = attribute(operation, L"select");
    for (const auto& [name, value] : attributes(operation)) {
        require(name == L"select" || (name == L"attribute" && info.kind == set),
                "Unknown generic XML patch operation attribute: " + rf::utf8(name));
        if (name == L"attribute") {
            require(!value.empty() && value.find_first_of(L"/: \t\r\n") == std::wstring::npos &&
                    value != L"xmlns", "Invalid generic XML patch attribute name");
            IXMLDOMAttribute* raw{};
            const auto created = base.createAttribute(Bstr(value).get(), &raw);
            const ComPtr<IXMLDOMAttribute> attribute_node(raw);
            require(SUCCEEDED(created) && attribute_node, "Invalid generic XML patch attribute name");
            edit.attribute_name = value;
        }
    }
    edit.target = find_target(base, info.label);
    const auto type = type_of(*edit.target);
    info.key = path_of(*edit.target);
    info.operation = xml_of(operation);

    if (info.kind == set) {
        // SET on an element without an attribute is intentionally a leaf-text edit.
        // REPLACE is the explicit way to overwrite element content containing markup.
        require(elements(operation).empty(), "Generic XML SET takes text content");
        info.value = node_text(operation);
        if (!edit.attribute_name.empty()) {
            require(type == NODE_ELEMENT, "Generic XML SET attribute requires an element target");
            const auto element = as_element(*edit.target);
            info.base = attribute(*element, edit.attribute_name);
            info.key += L"/@" + edit.attribute_name;
            info.label += L"/@" + edit.attribute_name;
        } else {
            require(type == NODE_ATTRIBUTE || type == NODE_TEXT || type == NODE_CDATA_SECTION ||
                    (type == NODE_ELEMENT && elements(*edit.target).empty()),
                    "Generic XML SET requires an attribute, text node or leaf element");
            info.base = node_text(*edit.target);
        }
        return edit;
    }

    auto payloads = elements(operation, true);
    if (info.kind == remove) {
        require(payloads.empty(), "Generic XML REMOVE has no payload");
        require(type == NODE_ATTRIBUTE || type == NODE_ELEMENT, "Generic XML REMOVE requires an element or attribute");
        const auto parent = parent_of(*edit.target);
        require(parent && type_of(*parent) == NODE_ELEMENT, "Generic XML REMOVE cannot remove the document root");
        info.base = type == NODE_ATTRIBUTE ? node_text(*edit.target) : xml_of(*edit.target);
        return edit;
    }

    require(type == NODE_ELEMENT && payloads.size() == 1,
            "Generic XML REPLACE and APPEND require an element target and one element payload");
    edit.payload = std::move(payloads.front());
    info.value = xml_of(*edit.payload);
    if (info.kind == replace) {
        info.base = xml_of(*edit.target);
    } else {
        const auto identity = append_identity(*edit.payload);
        for (auto& child : elements(*edit.target))
            require(append_identity(*child) != identity, "Generic XML APPEND would duplicate an existing entry");
        // '#' cannot be part of an XML name. The final field is opaque and can
        // contain slashes without being confused with an existing node's path.
        info.key += L"/#append/" + identity;
        info.label += L" + " + node_name(*edit.payload);
    }
    return edit;
}

std::vector<SelectedEdit> select_edits(IXMLDOMDocument2& base, IXMLDOMDocument2& patch) {
    auto root = root_of(patch);
    require(node_name(*root) == L"PATCH" && attributes(*root).empty(), "Expected an unqualified generic XML PATCH root");
    auto operations = elements(*root, true);
    require(!operations.empty(), "Generic XML patch has no operations");
    std::vector<SelectedEdit> result;
    result.reserve(operations.size());
    // Resolve every selector on the same original document. Repeated numeric
    // selectors keep their meaning as handlers add or remove siblings.
    for (const auto& operation : operations) {
        auto edit = read_edit(base, *operation);
        require(std::ranges::none_of(result, [&](const auto& existing) {
            return generic_xml_edits_overlap(existing.info, edit.info);
        }), "Overlapping generic XML patch operations for " + rf::utf8(edit.info.label));
        result.push_back(std::move(edit));
    }
    return result;
}

void apply_edit(IXMLDOMDocument3& base, const SelectedEdit& edit) {
    using enum GenericXmlEditKind;
    auto& target = *edit.target;
    const auto& info = edit.info;
    if (info.kind == set) {
        if (edit.attribute_name.empty()) {
            require(SUCCEEDED(target.put_text(Bstr(info.value).get())), "Cannot set generic XML patch value");
        } else {
            auto element = as_element(target);
            set_attribute(*element, edit.attribute_name, info.value);
        }
        return;
    }

    const auto parent = info.kind == append ? ComPtr<IXMLDOMNode>{} : parent_of(target);
    if (info.kind == remove && type_of(target) == NODE_ATTRIBUTE) {
        auto element = as_element(*parent);
        require(SUCCEEDED(element->removeAttribute(Bstr(node_name(target)).get())), "Cannot remove XML attribute");
        return;
    }
    if (info.kind == remove) {
        IXMLDOMNode* removed{};
        const auto status = parent->removeChild(&target, &removed);
        ComPtr<IXMLDOMNode> owned(removed);
        require(SUCCEEDED(status), "Cannot remove generic XML patch element");
        return;
    }

    IXMLDOMNode* raw{};
    const auto imported = base.importNode(edit.payload.get(), VARIANT_TRUE, &raw);
    const ComPtr<IXMLDOMNode> copy(raw);
    require(SUCCEEDED(imported) && copy, "Cannot import generic XML patch payload");
    raw = nullptr;
    const auto status = info.kind == append ? target.appendChild(copy.get(), &raw)
                                           : parent->replaceChild(copy.get(), &target, &raw);
    ComPtr<IXMLDOMNode> owned(raw);
    require(SUCCEEDED(status), "Cannot insert generic XML patch payload");
}

}

bool generic_xml_edits_overlap(const GenericXmlEdit& left, const GenericXmlEdit& right) noexcept {
    using enum GenericXmlEditKind;
    if (left.key == right.key) return true;
    const auto replaces_ancestor = [](const GenericXmlEdit& outer, const GenericXmlEdit& inner) {
        if (outer.kind == append || !inner.key.starts_with(outer.key)) return false;
        const auto relative = std::wstring_view(inner.key).substr(outer.key.size());
        // Setting leaf text leaves its attributes available to other edits.
        return relative.starts_with(L"/") && !(outer.kind == set && relative.starts_with(L"/@"));
    };
    return replaces_ancestor(left, right) || replaces_ancestor(right, left);
}

std::vector<GenericXmlEdit> load_generic_xml_patch(const path& base, const path& patch) {
    const Apartment apartment;
    auto document = read_xml(base);
    const auto patch_document = read_xml(patch);
    auto selected = select_edits(*document, *patch_document);
    std::vector<GenericXmlEdit> result;
    result.reserve(selected.size());
    for (auto& edit : selected) result.push_back(std::move(edit.info));
    return result;
}

std::string serialize_generic_xml_patch(std::span<const GenericXmlEdit> edits) {
    std::string result = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n<PATCH>\r\n";
    for (const auto& edit : edits) {
        result += rf::utf8(edit.operation);
        result += "\r\n";
    }
    result += "</PATCH>\r\n";
    return result;
}

namespace {
void apply_edits(IXMLDOMDocument2& document, std::span<const SelectedEdit> edits) {
    IXMLDOMDocument3* raw{};
    require(SUCCEEDED(document.QueryInterface(__uuidof(IXMLDOMDocument3), reinterpret_cast<void**>(&raw))) && raw,
            "Cannot edit generic XML patch document");
    const ComPtr<IXMLDOMDocument3> writable(raw);
    for (const auto& edit : edits) {
        if (edit.info.kind != GenericXmlEditKind::append) apply_edit(*writable, edit);
    }
    for (const auto& edit : edits) {
        if (edit.info.kind != GenericXmlEditKind::append) continue;
        // A disjoint SET or REPLACE may have introduced this key in the meantime.
        const auto identity = append_identity(*edit.payload);
        for (auto& sibling : elements(*edit.target))
            require(append_identity(*sibling) != identity, "Generic XML APPEND would duplicate a patched entry");
        apply_edit(*writable, edit);
    }
}
}

void validate_combined_generic_xml_patch(const path& base, std::string_view xml) {
    const Apartment apartment;
    const auto document = read_xml(base);
    IXMLDOMDocument2* raw{};
    const auto created = CoCreateInstance(__uuidof(DOMDocument60), nullptr, CLSCTX_INPROC_SERVER,
        __uuidof(IXMLDOMDocument2), reinterpret_cast<void**>(&raw));
    const ComPtr<IXMLDOMDocument2> patch(raw);
    require(SUCCEEDED(created) && patch, "Could not read the combined XML patch");
    // The input is serialized by the combiner from independently validated operations.
    VARIANT_BOOL loaded{};
    require(SUCCEEDED(patch->put_resolveExternals(VARIANT_FALSE)) &&
            SUCCEEDED(patch->put_preserveWhiteSpace(VARIANT_TRUE)) &&
            SUCCEEDED(patch->loadXML(Bstr(to_wide(xml)).get(), &loaded)) && loaded == VARIANT_TRUE,
            "Could not read the combined XML patch");
    const auto edits = select_edits(*document, *patch);
    apply_edits(*document, edits);
}

std::string apply_generic_xml_patch(const path& base, const path& patch) {
    const Apartment apartment;
    const auto document = read_xml(base);
    const auto patch_document = read_xml(patch);
    const auto edits = select_edits(*document, *patch_document);
    apply_edits(*document, edits);
    return serialize_rules(*document);
}

}
