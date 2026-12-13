#include "tooltip_xml.hpp"
#include "tooltip_templates.hpp"
#include "fixes/additive_mods/xml_nodes.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <set>

namespace rf::tooltip_xml {
namespace {

using namespace additive_mods::xml_nodes;

struct VanillaTemplate {
    std::wstring_view suffix;
    std::uint64_t capitalism;
    std::uint64_t pyramids;
    std::uint64_t gardens;
    std::uint64_t pyramids_discount;
    std::uint64_t gardens_discount;
};

// Keep the guard tied to the five actual stock file variants. A replacement
// routed by a mod never uses these signatures.
constexpr VanillaTemplate templates[]{
    {L"", 0xbb1d1194a166646bull, 0x07b5be63af70b531ull, 0x32d1d85a17f67aeeull,
        0xc30f49501ab06f5bull, 0x609cf29b92155431ull},
    {L".7", 0x252c189cc100b8b7ull, 0x723bec7fa53c6122ull, 0x70d99b7cb24c7b50ull,
        0, 0x642b4166d9a93202ull},
    {L".10", 0x042ea41989fa2973ull, 0x688d6fedfd8ffc45ull, 0x85b0219982de19dbull,
        0, 0x049f40b7f9b97ba3ull},
    {L".12", 0xbf1c9dbba83ad95full, 0xb7ec6bce34f7f8b2ull, 0x4a738b52d9e7b612ull,
        0, 0xeb3815317a2e3441ull},
    {L".16", 0x6fd774af5ed97bafull, 0xd2d0d823b955f109ull, 0x9ba60f400d5b20dcull,
        0, 0xff3f39fc0c0a975full},
};

struct Document {
    ComPtr<IXMLDOMDocument2> document;
    ComPtr<IXMLDOMElement> root;
};

Document load(const path& file) {
    std::error_code error;
    const auto size = std::filesystem::file_size(file, error);
    require(!error && size <= 32u * 1024u * 1024u, "Invalid tooltip XML file size: " + location(file));
    auto document = read_xml(file);
    auto root = root_of(*document);
    require(node_name(*root) == L"ROOT", "Expected ROOT in " + location(file));
    return {std::move(document), std::move(root)};
}

std::wstring markup(IXMLDOMNode& node) {
    Bstr value;
    require(SUCCEEDED(node.get_xml(value.receive())), "Could not read tooltip XML");
    return value.string();
}

std::wstring hash(std::wstring_view value) {
    const auto negative = value.starts_with(L'-');
    if (negative) value.remove_prefix(1);
    if (value.empty()) return {};
    const auto limit = static_cast<std::uint32_t>((std::numeric_limits<std::int32_t>::max)()) + negative;
    std::uint32_t number = 0;
    for (const auto digit : value) {
        if (digit < L'0' || digit > L'9') return {};
        const auto part = static_cast<std::uint32_t>(digit - L'0');
        if (number > (limit - part) / 10) return {};
        number = number * 10 + part;
    }
    return std::to_wstring(negative ? -static_cast<std::int64_t>(number) : number);
}

std::wstring string_key(IXMLDOMElement& element) {
    const auto primary = hash(attribute(element, L"hash"));
    const auto insensitive = hash(attribute(element, L"hash_i"));
    if (primary.empty() || insensitive.empty()) return {};
    return primary + L":" + insensitive;
}

bool valid_help_name(std::wstring_view name, bool tag) {
    return !name.empty() && std::ranges::all_of(name, [tag](wchar_t ch) {
        return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z') ||
               (ch >= L'0' && ch <= L'9') || ch == L'_' || ch == L'-' ||
               ch == L'.' || (!tag && ch == L' ');
    });
}

struct Key {
    std::wstring name;
    bool entry{};
};

Key key_of(IXMLDOMElement& element, Kind kind, std::size_t depth) {
    const auto tag = node_name(element);
    if (kind == Kind::help) {
        if (tag == L"ENTRY") {
            const auto name = attribute(element, L"name");
            return {valid_help_name(name, false) ? name : std::wstring{}, true};
        }
        return {valid_help_name(tag, true) ? tag : std::wstring{}, false};
    }
    if (depth == 0 && tag == L"CAT") return {hash(attribute(element, L"hash")), false};
    if (depth == 1 && tag == L"STRING") return {string_key(element), true};
    return {};
}

void require_plain_category(IXMLDOMElement& element, Kind kind) {
    const auto attrs = attributes(element);
    if (kind == Kind::help) {
        require(attrs.empty(), "Help patch category may only contain entries or other categories");
    } else {
        require(attrs.size() == 1 && attrs.front().first == L"hash", "Lookup patch category requires only its hash");
    }
}

void require_entry_shape(IXMLDOMElement& element, Kind kind) {
    Bstr namespace_uri;
    require(SUCCEEDED(element.get_namespaceURI(namespace_uri.receive())) && namespace_uri.string().empty(),
            "Tooltip patch entries must have no namespace");
    if (kind == Kind::rules_lookup) {
        require(elements(element).empty(), "Lookup patch STRING must contain plain text");
        return;
    }
    auto content = elements(element, true);
    require(!content.empty(), "Help patch ENTRY must contain a STRING or TRANSLATION");
    for (const auto& child : content) {
        const auto tag = node_name(*child);
        require(tag == L"STRING" || tag == L"TRANSLATION", "Unexpected element in help patch ENTRY");
    }
}

ComPtr<IXMLDOMElement> unique_entry(IXMLDOMNode& group, const Key& key, Kind kind, std::size_t depth) {
    ComPtr<IXMLDOMElement> result;
    for (auto& child : elements(group)) {
        const auto candidate = key_of(*child, kind, depth);
        if (candidate.entry != key.entry || candidate.name != key.name) continue;
        if (result) return {};
        result = std::move(child);
    }
    return result;
}

void set_text(IXMLDOMNode& node, std::wstring_view text) {
    require(SUCCEEDED(node.put_text(Bstr(text).get())), "Could not set tooltip text");
}

void append(IXMLDOMNode& parent, IXMLDOMNode& child) {
    IXMLDOMNode* inserted{};
    const auto status = parent.appendChild(&child, &inserted);
    const ComPtr<IXMLDOMNode> owned(inserted);
    require(SUCCEEDED(status), "Could not append tooltip XML");
}

ComPtr<IXMLDOMElement> stock_help_line(IXMLDOMElement& category, std::wstring_view id) {
    const auto entry = unique_entry(category, {std::wstring(id), true}, Kind::help, 1);
    ComPtr<IXMLDOMElement> line;
    if (!entry) return {};
    for (auto& child : elements(*entry)) {
        if (node_name(*child) != L"STRING") continue;
        if (line) return {};
        line = std::move(child);
    }
    return line;
}

struct PendingText {
    ComPtr<IXMLDOMNode> node;
    std::wstring text;
    bool changed{};
};

std::vector<PendingText> text_nodes(IXMLDOMNode& parent) {
    std::vector<PendingText> parts;
    for (auto& child : children(parent)) {
        DOMNodeType type{};
        require(SUCCEEDED(child->get_nodeType(&type)), "Could not read tooltip node type");
        if (type != NODE_TEXT && type != NODE_CDATA_SECTION) continue;
        auto text = node_text(*child);
        parts.push_back({std::move(child), std::move(text)});
    }
    return parts;
}

bool replace_clauses(IXMLDOMNode& node, std::span<const tooltip_templates::TextReplacement> edits) {
    auto parts = text_nodes(node);
    // Resolve every clause before mutating this entry. Unknown or repeated clauses preserve the entry.
    for (const auto& edit : edits) {
        PendingText* match{};
        std::size_t offset{};
        for (auto& part : parts) {
            const auto position = part.text.find(edit.before);
            if (position == std::wstring::npos) continue;
            if (match || part.text.find(edit.before, position + edit.before.size()) != std::wstring::npos)
                return false;
            match = &part;
            offset = position;
        }
        if (!match) return false;
        match->text.replace(offset, edit.before.size(), edit.after);
        match->changed = true;
    }
    for (auto& part : parts) if (part.changed) set_text(*part.node, part.text);
    return true;
}

bool correct_wonder(Document& stock, IXMLDOMElement& buildings, std::wstring_view id, const VanillaTemplate& known) {
    const auto node = stock_help_line(buildings, id);
    if (!node) return false;
    const auto full_text = node_text(*node);
    const auto measure = tooltip_templates::detail::fingerprint(full_text);
    const auto key = std::wstring(L"BUILDINGS/") + std::wstring(id);
    const bool pyramids = id == L"PYRAMIDS";
    if (measure != (pyramids ? known.pyramids : known.gardens)) return false;
    if (const auto* added = tooltip_templates::wonder_template(key, full_text).added_line) {
        IXMLDOMElement* bullet{};
        require(SUCCEEDED(stock.document->createElement(Bstr(L"BULLET").get(), &bullet)) && bullet,
                "Could not create the Pyramids discount bullet");
        const ComPtr<IXMLDOMElement> owned_bullet(bullet);
        IXMLDOMText* line{};
        require(SUCCEEDED(stock.document->createTextNode(Bstr(added).get(), &line)) && line,
                "Could not create the Pyramids discount text");
        const ComPtr<IXMLDOMText> owned_line(line);
        append(*node, *owned_bullet);
        append(*node, *owned_line);
        return true;
    }
    const auto discount = pyramids ? known.pyramids_discount : known.gardens_discount;
    auto parts = text_nodes(*node);
    const auto matches_discount = [discount](const PendingText& part) {
        return tooltip_templates::detail::fingerprint(part.text) == discount;
    };
    const auto match = std::ranges::find_if(parts, matches_discount);
    if (match == parts.end() || std::find_if(match + 1, parts.end(), matches_discount) != parts.end()) return false;
    const auto replacement = tooltip_templates::wonder_text(key, match->text);
    if (!replacement) return false;
    set_text(*match->node, *replacement);
    return true;
}

bool guarded_help_edit(IXMLDOMElement& category, std::wstring_view id, std::uint64_t signature,
                       std::span<const tooltip_templates::TextReplacement> edits) {
    const auto line = stock_help_line(category, id);
    return line && tooltip_templates::detail::fingerprint(node_text(*line)) == signature && replace_clauses(*line, edits);
}

bool correct_help(Document& stock, const VanillaTemplate& known, const tooltip_templates::LocalizedExpansion& extra,
                  const tooltip_templates::NationExpansion& nations) {
    using tooltip_templates::TextReplacement;
    bool changed = false;
    if (const auto buildings = unique_entry(*stock.root, {L"BUILDINGS", false}, Kind::help, 0)) {
        changed |= correct_wonder(stock, *buildings, L"PYRAMIDS", known);
        changed |= correct_wonder(stock, *buildings, L"HANGINGGARDENS", known);
        changed |= guarded_help_edit(*buildings, L"FORBIDDENCITY", extra.forbidden_city,
                                     std::array{extra.forbidden_city_income});
        changed |= guarded_help_edit(*buildings, L"PORCELAIN", extra.porcelain,
                                     std::array{extra.porcelain_income});
        constexpr std::array fort_hp{TextReplacement{L"33%", L"$NUMBER3%"}};
        changed |= guarded_help_edit(*buildings, L"REDFORT", extra.red_fort, fort_hp);
        changed |= guarded_help_edit(*buildings, L"REDFORTCTW", extra.red_fort_ctw, fort_hp);
        if (known.suffix == L".10") {
            changed |= guarded_help_edit(*buildings, L"TERRACOTTAARMY", 0x2ff7e8c75ce96e23ull,
                                         std::array{TextReplacement{L"$NUMBER3", L"$STRING3"}});
        }
    }
    if (const auto tribes = unique_entry(*stock.root, {L"TRIBES", false}, Kind::help, 0)) {
        changed |= guarded_help_edit(*tribes, L"TRIBE22", extra.dutch,
                                     std::array{extra.dutch_interest, TextReplacement{L"10%", L"$NUMBER5%"}});
        changed |= guarded_help_edit(*tribes, L"TRIBE11", nations.british, std::array{nations.fishing_boats});
        changed |= guarded_help_edit(*tribes, L"TRIBE18", nations.iroquois,
                                     std::array{TextReplacement{L"10%", L"$NUMBER1%"}});
        changed |= guarded_help_edit(*tribes, L"TRIBE20", nations.americans, std::array{nations.land_upgrades});
        changed |= guarded_help_edit(*tribes, L"TRIBE20CTW", nations.americans_ctw,
                                     std::array{nations.land_upgrades_ctw});
    }
    return changed;
}

bool correct_lookup(Document& stock, const VanillaTemplate& known, const tooltip_templates::LocalizedExpansion& extra) {
    const auto category = unique_entry(*stock.root, {L"3630095", false}, Kind::rules_lookup, 0);
    if (!category) return false;
    bool changed = false;
    if (const auto row = unique_entry(*category, {L"500231088:505352868", true}, Kind::rules_lookup, 1);
        row && elements(*row).empty()) {
        const auto text = node_text(*row);
        if (tooltip_templates::detail::fingerprint(text) == known.capitalism) {
            if (const auto replacement = tooltip_templates::capitalism(text)) {
                set_text(*row, *replacement);
                changed = true;
            }
        }
    }
    const auto socialism = unique_entry(*category, {L"783216897:788610393", true}, Kind::rules_lookup, 1);
    if (socialism && tooltip_templates::detail::fingerprint(node_text(*socialism)) == extra.socialism) {
        changed |= replace_clauses(*socialism, std::array{tooltip_templates::TextReplacement{L"20%", L"$NUMBER0%"}});
    }
    return changed;
}

bool correct_stock(Document& stock, Kind kind, std::wstring_view suffix) {
    static_assert(std::size(templates) == std::size(tooltip_templates::expansions));
    static_assert(std::size(templates) == std::size(tooltip_templates::nation_expansions));
    const auto known = std::ranges::find(templates, suffix, &VanillaTemplate::suffix);
    if (known == std::end(templates)) return false;
    const auto index = known - std::begin(templates);
    const auto& extra = tooltip_templates::expansions[index];
    return kind == Kind::help ? correct_help(stock, *known, extra, tooltip_templates::nation_expansions[index])
                              : correct_lookup(stock, *known, extra);
}

std::wstring variant_of(const path& stock, Kind kind) {
    auto name = stock.filename().wstring();
    for (auto& ch : name) {
        if (ch >= L'A' && ch <= L'Z') ch += L'a' - L'A';
    }
    const auto recognized = classify(name);
    require(recognized && !recognized->patch && recognized->kind == kind, "Unexpected Vanilla tooltip path " + location(stock));
    return std::wstring(recognized->suffix);
}

void replace(IXMLDOMDocument3& owner, IXMLDOMNode& group, IXMLDOMElement& patch, IXMLDOMElement* existing) {
    IXMLDOMNode* imported{};
    const auto status = owner.importNode(&patch, VARIANT_TRUE, &imported);
    const ComPtr<IXMLDOMNode> entry(imported);
    require(SUCCEEDED(status) && entry, "Could not import tooltip patch entry");
    if (existing) {
        IXMLDOMNode* replaced{};
        const auto replace_status = group.replaceChild(entry.get(), existing, &replaced);
        const ComPtr<IXMLDOMNode> old(replaced);
        require(SUCCEEDED(replace_status), "Could not replace tooltip patch entry");
    } else {
        append(group, *entry);
    }
}

struct Candidate {
    ComPtr<IXMLDOMElement> element;
    bool ambiguous{};
};

void visit_patch(IXMLDOMElement& base, IXMLDOMElement& patch, Kind kind, std::vector<std::wstring>& categories,
                 std::vector<Entry>* entries, IXMLDOMDocument3* owner) {
    require(categories.size() < 64, "Tooltip patch is nested too deeply");
    std::map<std::pair<bool, std::wstring>, Candidate> candidates;
    for (auto& child : elements(base)) {
        const auto key = key_of(*child, kind, categories.size());
        if (key.name.empty()) continue;
        auto& candidate = candidates[{key.entry, key.name}];
        if (candidate.element) candidate.ambiguous = true;
        else candidate.element = std::move(child);
    }
    std::set<std::pair<bool, std::wstring>> seen;
    for (auto& child : elements(patch, true)) {
        const auto key = key_of(*child, kind, categories.size());
        require(!key.name.empty(), "Invalid tooltip patch key");
        // HelpXML uppercases the entire lookup path before its case-sensitive XPath.
        require(kind != Kind::help || std::ranges::none_of(key.name, [](wchar_t ch) {
            return ch >= L'a' && ch <= L'z';
        }), "Help patch keys must use uppercase: " + rf::utf8(key.name));
        const auto identity = std::pair(key.entry, key.name);
        require(seen.insert(identity).second, "Duplicate tooltip patch key " + rf::utf8(key.name));
        const auto match = candidates.find(identity);
        auto* existing = match != candidates.end() ? match->second.element.get() : nullptr;
        require(match == candidates.end() || !match->second.ambiguous, "Ambiguous Vanilla tooltip key " + rf::utf8(key.name));
        if (!key.entry) {
            require_plain_category(*child, kind);
            require(existing != nullptr, "Missing Vanilla tooltip category " + rf::utf8(key.name));
            categories.push_back(key.name);
            visit_patch(*existing, *child, kind, categories, entries, owner);
            categories.pop_back();
            continue;
        }
        require_entry_shape(*child, kind);
        if (entries) {
            std::wstring label;
            for (const auto& category : categories) label += category + L"/";
            label += key.name;
            entries->push_back({categories, label, label, markup(*child),
                existing ? std::optional(markup(*existing)) : std::nullopt});
        }
        if (owner) replace(*owner, base, *child, existing);
    }
}

void process_patch(Document& stock, const path& file, Kind kind, std::vector<Entry>* entries) {
    const auto patch = load(file);
    require(attributes(*patch.root).empty(), "Tooltip patch ROOT may only contain categories or entries");
    std::vector<std::wstring> categories;
    ComPtr<IXMLDOMDocument3> owner;
    if (!entries) {
        IXMLDOMDocument3* raw{};
        const auto status = stock.document->QueryInterface(__uuidof(IXMLDOMDocument3), reinterpret_cast<void**>(&raw));
        owner.reset(raw);
        require(SUCCEEDED(status) && owner, "MSXML cannot import tooltip patch XML");
    }
    visit_patch(*stock.root, *patch.root, kind, categories, entries, owner.get());
}

struct PatchGroup {
    std::map<std::wstring, PatchGroup> children;
    std::vector<std::wstring_view> entries;
};

void write_group(std::wstring& result, Kind kind, const PatchGroup& group, unsigned depth) {
    const auto padding = std::wstring(depth, L'\t');
    for (const auto& entry : group.entries) result += padding + std::wstring(entry) + L"\r\n";
    for (const auto& [name, child] : group.children) {
        result += padding + (kind == Kind::help ? L"<" + name + L">" : L"<CAT hash=\"" + name + L"\">") + L"\r\n";
        write_group(result, kind, child, depth + 1);
        result += padding + L"</" + (kind == Kind::help ? name : std::wstring(L"CAT")) + L">\r\n";
    }
}

} // namespace

std::optional<FileName> classify(std::wstring_view lower_name) noexcept {
    for (const auto kind : {Kind::help, Kind::rules_lookup}) {
        const std::wstring_view stem = kind == Kind::help ? L"help" : L"rules_string_lookup";
        if (!lower_name.starts_with(stem)) continue;
        auto rest = lower_name.substr(stem.size());
        const auto patch = rest.starts_with(L".patch");
        if (patch) rest.remove_prefix(6);
        if (!rest.starts_with(L".xml")) continue;
        rest.remove_prefix(4);
        if (std::ranges::find(templates, rest, &VanillaTemplate::suffix) != std::end(templates))
            return FileName{kind, patch, rest};
    }
    return {};
}

std::wstring filename(Kind kind, bool patch, std::wstring_view suffix) {
    auto result = std::wstring(kind == Kind::help ? L"help" : L"rules_string_lookup");
    if (patch) result += L".patch";
    result += L".xml";
    result += suffix;
    return result;
}

std::vector<Entry> inspect(const path& stock, const path& patch, Kind kind) {
    const Apartment apartment;
    auto base = load(stock);
    correct_stock(base, kind, variant_of(stock, kind));
    std::vector<Entry> result;
    process_patch(base, patch, kind, &result);
    return result;
}

std::string serialize(Kind kind, std::span<const Entry> entries) {
    PatchGroup root;
    for (const auto& entry : entries) {
        auto* group = &root;
        for (const auto& category : entry.categories) group = &group->children[category];
        group->entries.push_back(entry.xml);
    }
    std::wstring result = L"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n<ROOT>\r\n";
    write_group(result, kind, root, 1);
    result += L"</ROOT>\r\n";
    return rf::utf8(result);
}

std::string prepare(const path& stock, const path& patch, Kind kind) {
    const Apartment apartment;
    auto base = load(stock);
    const auto corrected = correct_stock(base, kind, variant_of(stock, kind));
    require(corrected || !patch.empty(), "Unrecognized Vanilla tooltip template in " + location(stock));
    if (!patch.empty()) process_patch(base, patch, kind, nullptr);
    return serialize_rules(*base.document);
}

} // namespace rf::tooltip_xml
