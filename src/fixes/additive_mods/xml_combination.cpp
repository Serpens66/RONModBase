#include "xml_combination.hpp"
#include "xml_nodes.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <optional>
#include <ranges>
#include <set>

namespace rf::additive_mods {
namespace {

using namespace xml_nodes;
using Attributes = std::map<std::wstring, std::wstring>;
using Value = std::optional<std::wstring>;
constexpr std::wstring_view fragment_name = L"rules.patch.xml";

bool regular_file(const path& file) noexcept {
    const auto flags = GetFileAttributesW(file.c_str());
    return flags != INVALID_FILE_ATTRIBUTES && !(flags & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
}

bool plain_directory(const path& dir) noexcept {
    const auto flags = GetFileAttributesW(dir.c_str());
    return flags != INVALID_FILE_ATTRIBUTES && (flags & FILE_ATTRIBUTE_DIRECTORY) &&
        !(flags & FILE_ATTRIBUTE_REPARSE_POINT);
}

std::wstring lower_ascii(std::wstring text) {
    for (auto& ch : text)
        if (ch >= L'A' && ch <= L'Z') ch += L'a' - L'A';
    return text;
}

std::vector<path> source_files(const path& dir) {
    const auto data = dir / L"Data";
    if (!plain_directory(data)) return {};
    std::vector<path> files;
    for (const auto& entry : std::filesystem::directory_iterator(data)) {
        const auto file = entry.path();
        if (lower_ascii(file.extension().wstring()) == L".xml" && regular_file(file)) files.push_back(file);
    }
    return files;
}

std::string read_bytes(const path& file) {
    constexpr auto max_size = 32u * 1024u * 1024u;
    require(std::filesystem::file_size(file) <= max_size, "XML file exceeds 32 MiB: " + location(file));
    std::ifstream input(file, std::ios::binary);
    require(input.good(), "Cannot read " + location(file));
    std::string bytes{std::istreambuf_iterator<char>(input), {}};
    require(!input.bad() && bytes.size() <= max_size, "Cannot read " + location(file));
    return bytes;
}

struct Node {
    ComPtr<IXMLDOMElement> element;
    std::wstring name;
    Attributes attrs;
    std::wstring text;
    std::vector<std::pair<std::size_t, std::wstring>> mixed;
    std::vector<Node> children;
};

Node read_node(ComPtr<IXMLDOMElement> element, unsigned depth = 0) {
    require(depth < 100, "XML combination input is nested too deeply");
    Node node;
    node.name = node_name(*element);
    const auto attrs = attributes(*element);
    node.attrs.insert(attrs.begin(), attrs.end());
    std::wstring segment;
    const auto flush = [&] {
        if (has_text(segment)) node.mixed.emplace_back(node.children.size(), segment);
        node.text += segment;
        segment.clear();
    };
    for (auto& child : children(*element)) {
        DOMNodeType type{};
        require(SUCCEEDED(child->get_nodeType(&type)), "Cannot identify XML combination node");
        if (type == NODE_TEXT || type == NODE_CDATA_SECTION) {
            segment += node_text(*child);
        } else if (type == NODE_ELEMENT) {
            flush();
            IXMLDOMElement* raw{};
            require(SUCCEEDED(child->QueryInterface(__uuidof(IXMLDOMElement), reinterpret_cast<void**>(&raw))) && raw,
                    "Cannot read XML combination element");
            node.children.push_back(read_node(ComPtr<IXMLDOMElement>(raw), depth + 1));
        } else if (type != NODE_COMMENT) {
            flush();
            node.mixed.emplace_back(node.children.size(), L"<?" + node_name(*child) + L" " + node_text(*child));
        }
    }
    flush();
    if (!node.children.empty()) node.text.clear();
    else if (node.mixed.size() == 1 && node.mixed.front().second == node.text) node.mixed.clear();
    node.element = std::move(element);
    return node;
}

bool same_tree(const Node& left, const Node& right) {
    return left.name == right.name && left.attrs == right.attrs && left.text == right.text &&
        left.mixed == right.mixed && std::ranges::equal(left.children, right.children, same_tree);
}

void append_field(std::wstring& result, std::wstring_view value) {
    result += std::to_wstring(value.size());
    result += L':';
    result += value;
}

void append_tree(std::wstring& result, const Node& node) {
    append_field(result, node.name);
    append_field(result, std::to_wstring(node.attrs.size()));
    for (const auto& [name, value] : node.attrs) {
        append_field(result, name);
        append_field(result, value);
    }
    append_field(result, node.text);
    append_field(result, std::to_wstring(node.mixed.size()));
    for (const auto& [index, value] : node.mixed) {
        append_field(result, std::to_wstring(index));
        append_field(result, value);
    }
    append_field(result, std::to_wstring(node.children.size()));
    for (const auto& child : node.children) append_tree(result, child);
}

std::wstring fingerprint(const Node& node) {
    std::wstring payload;
    append_tree(payload, node);
    return to_wide(rf::sha256({reinterpret_cast<const std::uint8_t*>(payload.data()),
                              payload.size() * sizeof(wchar_t)}));
}

struct Identity {
    std::wstring key;
    std::wstring label;
};

std::wstring_view identity_text(std::wstring_view text) {
    const auto first = text.find_first_not_of(L" \t\r\n");
    if (first == std::wstring_view::npos) return {};
    return text.substr(first, text.find_last_not_of(L" \t\r\n") - first + 1);
}

Identity identity(const Node& node) {
    Identity result;
    for (const auto key : {L"id", L"name", L"hash", L"key", L"ID", L"NAME", L"KEY"}) {
        const auto found = node.attrs.find(key);
        if (found != node.attrs.end() && has_text(found->second)) {
            const auto text = std::wstring(identity_text(found->second));
            return {text, text};
        }
    }
    if (node.name == L"BONUS") {
        const auto preq = std::ranges::find(node.children, L"PREQ", &Node::name);
        if (preq != node.children.end()) {
            for (const auto& [key, value] : preq->attrs) {
                if (!result.label.empty()) result.label += L", ";
                result.label += value;
                append_field(result.key, key);
                append_field(result.key, identity_text(value));
            }
        }
        return result;
    }
    // The full tuple distinguishes duplicate internal unit/building names.
    // Unknown repeated records are only accepted when unchanged.
    for (const auto key : {L"NAME", L"KEY", L"GRAPH", L"WHERE", L"TYPENAME"}) {
        const auto found = std::ranges::find(node.children, key, &Node::name);
        if (found != node.children.end() && has_text(found->text)) {
            if (result.label.empty()) result.label = identity_text(found->text);
            append_field(result.key, key);
            append_field(result.key, identity_text(found->text));
        }
    }
    return result;
}

struct FieldValue {
    IXMLDOMElement* element;
    std::wstring attribute;
    Value original;
    Value value;
};

struct FieldChange {
    std::wstring display;
    FieldValue primary;
    std::optional<FieldValue> secondary;
};

using Changes = std::map<std::wstring, FieldChange>;

Value attr_value(const Node& node, const std::wstring& attr) {
    const auto value = node.attrs.find(attr);
    return value == node.attrs.end() ? std::nullopt : Value{value->second};
}

bool couple_building_support(const Node& base, const Node& input, const std::wstring& key,
                             const std::wstring& label, Changes& changes) {
    // The engine applies each ramp amount to its paired resource. A field-wise merge could charge a third cost.
    for (const auto* slot : {L"0", L"1"}) {
        const auto resource = std::wstring(L"SUPPORT") + slot;
        const auto amount = std::wstring(L"SUPPORTVALUE") + slot;
        const auto type_node = std::ranges::find(base.children, resource, &Node::name);
        const auto amount_node = std::ranges::find(base.children, amount, &Node::name);
        if (type_node == base.children.end() || amount_node == base.children.end()) continue;
        const auto type_index = type_node - base.children.begin();
        const auto amount_index = amount_node - base.children.begin();
        const auto type_key = key + L"/" + std::to_wstring(type_index) + L"/text()";
        const auto amount_key = key + L"/" + std::to_wstring(amount_index) + L"/text()";
        if (!changes.contains(type_key) && !changes.contains(amount_key)) continue;
        if (std::ranges::count(base.children, resource, &Node::name) != 1 ||
            std::ranges::count(base.children, amount, &Node::name) != 1) return false;
        changes.erase(type_key);
        changes.erase(amount_key);
        changes.emplace(key + L"/ramp:" + slot, FieldChange{
            label + L"/" + resource + L" + " + amount,
            {type_node->element.get(), {}, type_node->text, input.children[type_index].text},
            FieldValue{amount_node->element.get(), {}, amount_node->text, input.children[amount_index].text}});
    }
    return true;
}

bool collect_diff(const Node& base, const Node& input, const std::wstring& key, const std::wstring& label,
                  Changes& changes) {
    if (base.name != input.name || base.mixed != input.mixed ||
        base.children.size() != input.children.size()) return false;
    if (base.text != input.text) {
        if (!base.mixed.empty() || !input.mixed.empty()) return false;
        changes.emplace(key + L"/text()", FieldChange{label, {base.element.get(), {}, base.text, input.text}, {}});
    }
    std::set<std::wstring> attr_names;
    for (const auto& [name, unused] : base.attrs) attr_names.insert(name);
    for (const auto& [name, unused] : input.attrs) attr_names.insert(name);
    for (const auto& name : attr_names) {
        const auto old = attr_value(base, name);
        const auto value = attr_value(input, name);
        if (old == value) continue;
        if (name == L"xmlns" || name.contains(L':')) return false;
        changes.emplace(key + L"/@" + name, FieldChange{label + L"/@" + name,
            {base.element.get(), name, old, value}, {}});
    }

    std::map<std::wstring, std::size_t> tag_count;
    for (const auto& child : base.children) ++tag_count[child.name];
    std::vector<Identity> identities;
    std::map<std::pair<std::wstring, std::wstring>, std::size_t> identity_count;
    for (const auto& child : base.children) {
        auto id = identity(child);
        ++identity_count[{child.name, id.key}];
        identities.push_back(std::move(id));
    }
    for (std::size_t index = 0; index < base.children.size(); ++index) {
        const auto& original = base.children[index];
        const auto& changed = input.children[index];
        if (original.name != changed.name) return false;
        const auto& id = identities[index];
        if (identity(changed).key != id.key) return false;
        const bool repeated = tag_count.at(original.name) > 1;
        if (repeated && (id.key.empty() || identity_count.at({original.name, id.key}) > 1)) {
            if (!same_tree(original, changed)) return false;
            continue;
        }
        const auto field_key = key + L"/" + std::to_wstring(index);
        const auto field_label = (label.empty() ? L"" : label + L"/") + original.name +
            (id.label.empty() ? L"" : L" [" + id.label + L"]");
        if (!collect_diff(original, changed, field_key, field_label, changes)) return false;
    }
    return base.name != L"BUILDING" || couple_building_support(base, input, key, label, changes);
}

std::wstring section_label(const Node& section) {
    const auto id = identity(section);
    return section.name + (id.label.empty() ? L"" : L" [" + id.label + L"]");
}

bool collect_rules_diff(const Node& base, const Node& input, Changes& changes,
                        std::set<std::size_t>& replaced_sections) {
    if (base.name != L"ROOT" || input.name != L"ROOT" || base.attrs != input.attrs ||
        base.text != input.text || base.mixed != input.mixed || base.children.size() != input.children.size())
        return false;
    std::set<std::pair<std::wstring, std::wstring>> seen;
    for (std::size_t index = 0; index < base.children.size(); ++index) {
        const auto& original = base.children[index];
        const auto& modified = input.children[index];
        const auto id = identity(original).key;
        if (original.name != modified.name || id != identity(modified).key ||
            !seen.emplace(original.name, id).second) return false;
        Changes section_changes;
        if (collect_diff(original, modified, L"/" + std::to_wstring(index),
                         section_label(original), section_changes))
            changes.merge(section_changes);
        else
            replaced_sections.insert(index);
    }
    return true;
}

struct Document {
    ComPtr<IXMLDOMDocument2> document;
    Node root;
};

Document load_document(const path& file) {
    auto doc = read_xml(file);
    auto root = read_node(root_of(*doc));
    return {std::move(doc), std::move(root)};
}

template<class Ref>
auto constant_target(Ref& root, const RuleField& field) {
    const auto group = std::ranges::find(root.children, L"CONSTANTS", &Node::name);
    require(root.name == L"ROOT" && group != root.children.end() &&
        std::ranges::count(root.children, L"CONSTANTS", &Node::name) == 1, "Invalid rules XML");
    const auto item = std::ranges::find(group->children, field.element, &Node::name);
    require(item != group->children.end() && std::ranges::count(group->children, field.element, &Node::name) == 1 &&
        item->attrs.contains(field.attribute), "Unknown or ambiguous fragment field " +
        rf::utf8(field.element + L"/@" + field.attribute));
    return std::pair(group, item);
}

void apply_fragment(const RulePatch& patch, const Node& base, Node& input, Changes& changes) {
    for (const auto& change : patch.changes) {
        const auto [base_group, base_item] = constant_target(base, change.field);
        const auto [group, item] = constant_target(input, change.field);
        const auto field_key = L"/" + std::to_wstring(base_group - base.children.begin()) +
            L"/" + std::to_wstring(base_item - base_group->children.begin()) + L"/@" + change.field.attribute;
        changes.insert_or_assign(field_key, FieldChange{L"CONSTANTS/" + change.field.element + L"/@" +
            change.field.attribute, {base_item->element.get(), change.field.attribute,
            base_item->attrs.at(change.field.attribute), change.value}, {}});
        item->attrs.at(change.field.attribute) = change.value;
        set_attribute(*item->element, change.field.attribute, change.value);
    }
}

struct SourceFile {
    path full;
    path fragment;
};

struct FileInput {
    std::size_t source;
    Changes changes;
    std::string bytes;
    bool structure{};
    std::set<std::size_t> replaced_sections;
    Document document;
};

XmlAlternative alternative(const Value& value) {
    return {value ? L"value:" + *value : L"absent", value.value_or(L""), {}, value.has_value()};
}

XmlAlternative alternative(const FieldChange& change, bool original) {
    const auto& primary = original ? change.primary.original : change.primary.value;
    if (!change.secondary) return alternative(primary);
    const auto& secondary = original ? change.secondary->original : change.secondary->value;
    auto first = alternative(primary);
    const auto second = alternative(secondary);
    std::wstring pair_key = L"pair:";
    append_field(pair_key, first.key);
    append_field(pair_key, second.key);
    return {std::move(pair_key), first.label + L" / " + second.label, {}, true};
}

void offer(XmlConflict& conflict, XmlAlternative candidate, std::size_t source) {
    const auto existing = std::ranges::find(conflict.alternatives, candidate.key, &XmlAlternative::key);
    if (existing != conflict.alternatives.end()) {
        existing->sources.push_back(source);
        conflict.proposed = static_cast<std::size_t>(existing - conflict.alternatives.begin());
    } else {
        candidate.sources.push_back(source);
        conflict.proposed = conflict.alternatives.size();
        conflict.alternatives.push_back(std::move(candidate));
    }
}

std::size_t choose(XmlConflict& conflict, const XmlCombinationChoices& choices, XmlCombination& result) {
    const auto count = std::ranges::count_if(conflict.alternatives, [](const auto& value) {
        return !value.sources.empty();
    });
    conflict.selected = conflict.proposed;
    if (count < 2) return conflict.selected;
    if (const auto choice = choices.find(conflict.key); choice != choices.end()) {
        const auto selected = std::ranges::find(conflict.alternatives, choice->second, &XmlAlternative::key);
        if (selected != conflict.alternatives.end())
            conflict.selected = static_cast<std::size_t>(selected - conflict.alternatives.begin());
    }
    result.conflicts.push_back(conflict);
    return conflict.selected;
}

void put_text(IXMLDOMDocument2& document, IXMLDOMElement& element, std::wstring_view text) {
    // Keep the comments around an edited leaf. Empty text is valid.
    for (const auto& child : children(element)) {
        DOMNodeType type{};
        require(SUCCEEDED(child->get_nodeType(&type)), "Cannot identify the XML text node");
        if (type != NODE_TEXT && type != NODE_CDATA_SECTION) continue;
        IXMLDOMNode* removed{};
        const auto status = element.removeChild(child.get(), &removed);
        const ComPtr<IXMLDOMNode> release(removed);
        require(SUCCEEDED(status), "Cannot replace XML text");
    }
    if (text.empty()) return;
    IXMLDOMText* raw{};
    const Bstr value(text);
    require(SUCCEEDED(document.createTextNode(value.get(), &raw)) && raw, "Cannot create XML text");
    const ComPtr<IXMLDOMText> node(raw);
    IXMLDOMNode* appended{};
    const auto status = element.appendChild(node.get(), &appended);
    const ComPtr<IXMLDOMNode> release(appended);
    require(SUCCEEDED(status), "Cannot write XML text");
}

void set_value(IXMLDOMDocument2& document, const FieldValue& field) {
    if (field.attribute.empty()) put_text(document, *field.element, field.value.value_or(L""));
    else if (field.value) set_attribute(*field.element, field.attribute, *field.value);
    else require(SUCCEEDED(field.element->removeAttribute(Bstr(field.attribute).get())),
                 "Cannot remove XML attribute");
}

void replace_section(IXMLDOMDocument2& document, IXMLDOMElement& root, IXMLDOMElement& original,
                     IXMLDOMElement& replacement) {
    IXMLDOMDocument3* raw{};
    require(SUCCEEDED(document.QueryInterface(__uuidof(IXMLDOMDocument3), reinterpret_cast<void**>(&raw))) && raw,
            "The XML reader cannot import a combination section");
    const ComPtr<IXMLDOMDocument3> document3(raw);
    IXMLDOMNode* imported{};
    require(SUCCEEDED(document3->importNode(&replacement, VARIANT_TRUE, &imported)) && imported,
            "Cannot import XML combination section");
    const ComPtr<IXMLDOMNode> node(imported);
    IXMLDOMNode* replaced{};
    const auto status = root.replaceChild(node.get(), &original, &replaced);
    const ComPtr<IXMLDOMNode> released(replaced);
    require(SUCCEEDED(status), "Cannot replace XML combination section");
}

bool merge_section(const path& relative, Document& base, std::size_t index, const std::vector<FileInput>& inputs,
                   const XmlCombinationChoices& choices, XmlCombination& result) {
    const auto& original = base.root.children.at(index);
    XmlConflict row{relative.generic_wstring() + L":section:" + std::to_wstring(index), relative,
        section_label(original), {{fingerprint(original), L"", {}, true}}, 0, 0, false, true, true};
    std::map<std::wstring, IXMLDOMElement*> candidates;
    const auto prefix = L"/" + std::to_wstring(index) + L"/";
    for (const auto& input : inputs) {
        const auto& node = input.document.root.children.at(index);
        const auto field = input.changes.lower_bound(prefix);
        const bool assigned = field != input.changes.end() && field->first.starts_with(prefix);
        if (!assigned && same_tree(original, node)) continue;
        auto key = fingerprint(node);
        candidates.try_emplace(key, node.element.get());
        offer(row, {std::move(key), L"", {}, true}, input.source);
    }
    const auto selected = choose(row, choices, result);
    if (selected == 0) return false;
    replace_section(*base.document, *base.root.element, *original.element,
                    *candidates.at(row.alternatives[selected].key));
    return true;
}

void merge_fields(const path& relative, Document& base, const std::vector<FileInput>& inputs,
                  const XmlCombinationChoices& choices, XmlCombination& result) {
    struct Field {
        XmlConflict conflict;
        std::map<std::wstring, const FieldChange*> candidates;
    };
    std::map<std::wstring, Field> fields;
    std::map<std::wstring, std::size_t> replaced;
    for (const auto& input : inputs)
        for (const auto index : input.replaced_sections)
            replaced.emplace(L"/" + std::to_wstring(index) + L"/", index);
    for (const auto& input : inputs) {
        for (const auto& [key, change] : input.changes) {
            // A whole-section choice covers the scalar edits inside it.
            const auto section = key.find(L'/', 1);
            if (section != std::wstring::npos && replaced.contains(key.substr(0, section + 1))) continue;
            auto [entry, inserted] = fields.try_emplace(key);
            auto& field = entry->second;
            auto& row = field.conflict;
            if (inserted) {
                auto label = change.display;
                if (relative.filename() == L"rules.xml" && label.starts_with(L"CONSTANTS/"))
                    label.erase(0, std::wstring_view(L"CONSTANTS/").size());
                row = {relative.generic_wstring() + L":" + key, relative, std::move(label),
                       {alternative(change, true)}, 0, 0, false, change.primary.original.has_value()};
            }
            auto candidate = alternative(change, false);
            field.candidates.try_emplace(candidate.key, &change);
            offer(row, std::move(candidate), input.source);
        }
    }
    bool changed = false;
    for (const auto& [prefix, index] : replaced)
        changed |= merge_section(relative, base, index, inputs, choices, result);
    for (auto& [key, field] : fields) {
        const auto selected = choose(field.conflict, choices, result);
        if (selected == 0) continue;
        const auto* change = field.candidates.at(field.conflict.alternatives[selected].key);
        set_value(*base.document, change->primary);
        if (change->secondary) set_value(*base.document, *change->secondary);
        changed = true;
    }
    if (changed) result.files.emplace(relative, serialize_rules(*base.document));
}

void merge_files(const path& relative, const Document* base, const std::vector<FileInput>& inputs,
                 const XmlCombinationChoices& choices, XmlCombination& result) {
    const auto original = base ? fingerprint(base->root) : std::wstring{};
    XmlConflict conflict{relative.generic_wstring() + L":file", relative, relative.filename().wstring(),
        {{original, L"", {}, base != nullptr}}, 0, 0, true, base != nullptr};
    std::map<std::wstring, const std::string*> candidates;
    for (const auto& input : inputs) {
        auto key = fingerprint(input.document.root);
        candidates.try_emplace(key, &input.bytes);
        offer(conflict, {std::move(key), L"", {}, true}, input.source);
    }
    const auto selected = choose(conflict, choices, result);
    if (selected == 0) return;
    result.files.emplace(relative, *candidates.at(conflict.alternatives[selected].key));
}

} // namespace

bool has_xml_combination_inputs(const path&, const path& package_dir) {
    return !source_files(package_dir).empty();
}

XmlCombination merge_xml_combination(const path& game_root, std::span<const path> package_dirs,
                                      const XmlCombinationChoices& choices) {
    const Apartment apartment;
    std::map<path, std::map<std::size_t, SourceFile>> files;
    for (std::size_t index = 0; index < package_dirs.size(); ++index) {
        for (const auto& file : source_files(package_dirs[index])) {
            auto name = lower_ascii(file.filename().wstring());
            const bool fragment = name == fragment_name;
            if (fragment) name = L"rules.xml";
            auto& source = files[path(L"Data") / name][index];
            auto& slot = fragment ? source.fragment : source.full;
            require(slot.empty(), "Duplicate case-insensitive XML combination path " + location(file));
            slot = file;
        }
    }
    XmlCombination result;
    for (const auto& [relative, sources] : files) {
        const auto stock = game_root / relative;
        auto base = regular_file(stock) ? std::make_optional(load_document(stock)) : std::nullopt;
        std::vector<FileInput> inputs;
        for (const auto& [index, source] : sources) {
            const auto file = source.full.empty() ? stock : source.full;
            auto bytes = read_bytes(file);
            auto input = load_document(file);
            FileInput item{};
            item.source = index;
            item.structure = !base;
            if (base && !source.full.empty()) {
                item.structure = relative.filename() == L"rules.xml"
                    ? !collect_rules_diff(base->root, input.root, item.changes, item.replaced_sections)
                    : !collect_diff(base->root, input.root, L"", L"", item.changes);
            }
            if (!source.fragment.empty()) {
                require(base.has_value(), "The game rules are missing for " + location(source.fragment));
                const auto patch = load_rule_patch(source.fragment, source.fragment.parent_path().parent_path().filename().wstring());
                apply_fragment(patch, base->root, input.root, item.changes);
            }
            if (!item.structure && item.changes.empty() && item.replaced_sections.empty()) continue;
            item.bytes = source.fragment.empty() ? std::move(bytes) : serialize_rules(*input.document);
            item.document = std::move(input);
            inputs.push_back(std::move(item));
        }
        if (inputs.empty()) continue;
        if (!base || std::ranges::any_of(inputs, &FileInput::structure))
            merge_files(relative, base ? &*base : nullptr, inputs, choices, result);
        else
            merge_fields(relative, *base, inputs, choices, result);
    }
    return result;
}

} // namespace rf::additive_mods
