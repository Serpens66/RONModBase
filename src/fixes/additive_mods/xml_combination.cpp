#include "xml_combination.hpp"
#include "rules.hpp"
#include "generic_xml_patch.hpp"
#include "mods/tooltip_xml.hpp"
#include "xml_nodes.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <numeric>
#include <optional>
#include <ranges>
#include <set>

namespace rf::additive_mods {
namespace {

using namespace xml_nodes;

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

struct SourceName {
    std::wstring target;
    std::wstring patch;
    bool fragment{};
};

struct Category {
    std::wstring_view path;
    bool recursive;
};

constexpr Category categories[] = {
    {L"", false}, {L"ai/scripts", false}, {L"art", true}, {L"conquest", true}, {L"Data", false},
    {L"mapstyles", false}, {L"scenario", true}, {L"sounds", true}, {L"terrain art", true},
    {L"tribes", false}, {L"replays", false}, {L"saves", false},
};

std::optional<SourceName> source_name(std::wstring_view name) {
    for (const std::wstring_view suffix : {L".7", L".10", L".12", L".16"})
        if (name.ends_with(suffix)) {
            const auto body = name.substr(0, name.size() - suffix.size());
            if (!body.ends_with(L".xml")) return {};
            auto result = source_name(body);
            if (result) {
                result->target += suffix;
                result->patch += suffix;
            }
            return result;
        }
    if (!name.ends_with(L".xml")) return {};
    const auto stem = name.substr(0, name.size() - 4);
    if (stem.empty()) return {};
    if (stem.ends_with(L".patch")) {
        if (stem.size() == 6) return {};
        return SourceName{std::wstring(stem.substr(0, stem.size() - 6)) + L".xml", std::wstring(name), true};
    }
    return SourceName{std::wstring(name), std::wstring(stem) + L".patch.xml", false};
}

bool clean_relative_path(const path& relative) {
    if (relative.has_root_path()) return false;
    for (const auto& part : relative) {
        const auto text = part.wstring();
        if (text.empty() || text == L"." || text == L".." || text.ends_with(L'.') || text.ends_with(L' ') ||
            text.find_first_of(L"<>:\"/\\|?*") != std::wstring::npos ||
            std::ranges::any_of(text, [](wchar_t ch) { return ch < L' '; })) return false;
    }
    return !relative.empty();
}

bool valid_output_path(const path& relative) {
    if (!clean_relative_path(relative)) return false;
    const auto name = lower_ascii(relative.filename().wstring());
    const auto parent = lower_ascii(relative.parent_path().generic_wstring());
    const auto variant = source_name(name);
    if (!variant) return false;
    if (parent.empty()) return variant->target != L"info.xml" && variant->target != L"ronfixes-info.xml" &&
        variant->target != combination_asset_manifest;
    return std::ranges::any_of(categories, [&](const auto& category) {
        if (category.path.empty()) return false;
        const auto key = lower_ascii(std::wstring(category.path));
        return parent == key || (category.recursive && parent.starts_with(key + L"/"));
    });
}

std::vector<std::pair<path, path>> source_files(const path& package) {
    std::vector<std::pair<path, path>> files;
    if (!plain_directory(package)) return files;
    for (const auto& category : categories) {
        const auto dir = category.path.empty() ? package : package / category.path;
        if (category.path == L"ai/scripts" && !plain_directory(package / L"ai")) continue;
        if (!plain_directory(dir)) continue;
        for (auto iter = std::filesystem::recursive_directory_iterator(dir);
             iter != std::filesystem::recursive_directory_iterator(); ++iter) {
            const auto& file = iter->path();
            if (!category.recursive || !plain_directory(file)) iter.disable_recursion_pending();
            if (!regular_file(file)) continue;
            const auto relative = path(category.path) / lower_ascii(file.lexically_relative(dir).generic_wstring());
            if (valid_output_path(relative)) files.emplace_back(relative, file);
        }
    }
    return files;
}

std::string read_bytes(const path& file) {
    constexpr auto max_size = 32u * 1024u * 1024u;
    require(std::filesystem::file_size(file) <= max_size, "Combination input exceeds 32 MiB: " + location(file));
    std::ifstream input(file, std::ios::binary);
    require(input.good(), "Cannot read " + location(file));
    std::string bytes{std::istreambuf_iterator<char>(input), {}};
    require(!input.bad() && bytes.size() <= max_size, "Cannot read " + location(file));
    return bytes;
}

std::wstring digest(std::string_view value) {
    return to_wide(rf::sha256({reinterpret_cast<const std::uint8_t*>(value.data()), value.size()}));
}

struct SourceFile {
    path full;
    path fragment;
};
using Sources = std::map<std::size_t, SourceFile>;

std::vector<std::pair<path, path>> declared_assets(const path& package) {
    const auto manifest = package / combination_asset_manifest;
    if (!plain_directory(package) || !regular_file(manifest)) return {};
    const auto doc = read_xml(manifest);
    const auto root = root_of(*doc);
    require(node_name(*root) == L"ASSETS", "Invalid combination asset manifest: " + location(manifest));
    std::set<path> seen;
    std::vector<std::pair<path, path>> result;
    for (const auto& entry : elements(*root)) {
        require(node_name(*entry) == L"FILE", "Expected FILE in " + location(manifest));
        const path source_path(attribute(*entry, L"path"));
        require(valid_combination_asset_path(source_path), "Invalid combination asset path: " + location(source_path));
        const path relative(lower_ascii(source_path.generic_wstring()));
        require(seen.insert(relative).second, "Duplicate combination asset: " + location(relative));
        auto parent = package;
        for (const auto& part : source_path.parent_path()) {
            parent /= part;
            require(plain_directory(parent), "Invalid combination asset directory: " + location(parent));
        }
        const auto source = package / source_path;
        require(regular_file(source), "Missing or invalid combination asset: " + location(source));
        result.emplace_back(relative, source);
    }
    return result;
}

XmlAlternative alternative(std::optional<std::wstring> value) {
    if (!value) return {L"absent", {}, {}, false};
    return {L"value:" + *value, std::move(*value), {}, true};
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
        if (selected != conflict.alternatives.end()) {
            conflict.selected = static_cast<std::size_t>(selected - conflict.alternatives.begin());
        }
    }
    result.conflicts.push_back(conflict);
    return conflict.selected;
}

template<class Entry>
struct Row {
    XmlConflict conflict;
    std::map<std::wstring, Entry> edits;
};

template<class Entry>
void add_edit(Row<Entry>& row, Entry entry, XmlAlternative candidate, std::size_t source) {
    row.edits.try_emplace(candidate.key, std::move(entry));
    offer(row.conflict, std::move(candidate), source);
}

template<class Entry>
std::vector<Entry> select_edits(std::map<std::wstring, Row<Entry>>& rows, const XmlCombinationChoices& choices,
                               XmlCombination& result) {
    std::vector<Entry> selected;
    for (auto& [key, row] : rows) {
        const auto index = choose(row.conflict, choices, result);
        if (index) selected.push_back(std::move(row.edits.at(row.conflict.alternatives[index].key)));
    }
    return selected;
}

XmlConflict entry_conflict(const path& relative, std::wstring_view key, std::wstring_view label,
                           std::optional<std::wstring> base) {
    const auto present = base.has_value();
    auto original = alternative(std::move(base));
    original.key = L"base:" + original.key;
    return {relative.generic_wstring() + L":" + std::wstring(key), relative, std::wstring(label),
            {std::move(original)}, 0, 0, false, present};
}

std::string merge_text_patches(const path& relative, const path& stock, tooltip_xml::Kind kind,
                               const Sources& sources, const XmlCombinationChoices& choices, XmlCombination& result) {
    std::map<std::wstring, Row<tooltip_xml::Entry>> rows;
    for (const auto& [index, source] : sources) {
        if (!source.full.empty() || source.fragment.empty()) continue;
        for (auto& entry : tooltip_xml::inspect(stock, source.fragment, kind)) {
            auto [position, added] = rows.try_emplace(entry.key);
            auto& row = position->second;
            if (added) row.conflict = entry_conflict(relative, entry.key, entry.label, entry.base);
            auto candidate = alternative(entry.xml);
            add_edit(row, std::move(entry), std::move(candidate), index);
        }
    }
    const auto selected = select_edits(rows, choices, result);
    return selected.empty() ? std::string{} : tooltip_xml::serialize(kind, selected);
}

struct GenericContribution {
    std::size_t source;
    GenericXmlEdit edit;
};

std::vector<std::vector<std::size_t>> overlapping_edits(std::span<const GenericContribution> input) {
    std::vector<std::size_t> groups(input.size());
    std::iota(groups.begin(), groups.end(), std::size_t{});
    const auto find = [&](std::size_t index) {
        while (groups[index] != index) index = groups[index];
        return index;
    };
    for (std::size_t right = 0; right < input.size(); ++right) {
        for (std::size_t left = 0; left < right; ++left) {
            if (generic_xml_edits_overlap(input[left].edit, input[right].edit)) groups[find(right)] = find(left);
        }
    }
    std::vector<std::vector<std::size_t>> result(input.size());
    for (std::size_t index = 0; index < input.size(); ++index) result[find(index)].push_back(index);
    std::erase_if(result, [](const auto& group) { return group.empty(); });
    return result;
}

std::vector<GenericXmlEdit> select_overlaps(std::span<const GenericContribution> input,
                                            std::span<const std::size_t> group, std::size_t preferred) {
    std::vector<std::size_t> accepted;
    const auto add = [&](std::size_t index) {
        if (std::ranges::none_of(accepted, [&](auto other) {
                return generic_xml_edits_overlap(input[index].edit, input[other].edit);
            })) accepted.push_back(index);
    };
    for (const auto index : group)
        if (input[index].source == preferred) add(index);
    for (const auto index : group | std::views::reverse)
        if (input[index].source != preferred) add(index);
    std::ranges::sort(accepted);
    std::vector<GenericXmlEdit> result;
    for (const auto index : accepted) result.push_back(input[index].edit);
    return result;
}

void merge_overlaps(const path& relative, std::span<const GenericContribution> input, std::span<const std::size_t> group,
                    const XmlCombinationChoices& choices, XmlCombination& result,
                    std::vector<GenericXmlEdit>& selected) {
    std::map<std::wstring, const GenericXmlEdit*> areas;
    std::vector<std::size_t> owners;
    for (const auto index : group) {
        areas.try_emplace(input[index].edit.key, &input[index].edit);
        if (owners.empty() || owners.back() != input[index].source) owners.push_back(input[index].source);
    }
    std::wstring key = L"overlap:";
    std::wstring label;
    std::wstring base;
    for (const auto& [area, edit] : areas) {
        key += std::to_wstring(area.size()) + L":" + area;
        if (!label.empty()) label += L" + ";
        label += edit->label;
        if (!edit->base.empty()) base += edit->label + L": " + edit->base + L"\r\n";
    }
    auto conflict = entry_conflict(relative, key, label, base);
    std::map<std::wstring, std::vector<GenericXmlEdit>> candidates;
    for (const auto owner : owners) {
        auto candidate = select_overlaps(input, group, owner);
        auto serialized = serialize_generic_xml_patch(candidate);
        const auto candidate_key = L"operations:" + digest(serialized);
        std::wstring value;
        for (const auto& edit : candidate) value += edit.operation + L"\r\n";
        candidates.try_emplace(candidate_key, std::move(candidate));
        offer(conflict, {candidate_key, std::move(value), {}, true}, owner);
    }
    const auto index = choose(conflict, choices, result);
    if (index) {
        auto& winner = candidates.at(conflict.alternatives[index].key);
        selected.insert(selected.end(), std::make_move_iterator(winner.begin()), std::make_move_iterator(winner.end()));
    }
}

std::string merge_generic_patches(const path& relative, const path& stock, const Sources& sources,
                                  const XmlCombinationChoices& choices, XmlCombination& result) {
    std::vector<GenericContribution> input;
    for (const auto& [index, source] : sources) {
        if (!source.full.empty() || source.fragment.empty()) continue;
        for (auto& entry : load_generic_xml_patch(stock, source.fragment)) input.push_back({index, std::move(entry)});
    }
    std::map<std::wstring, std::size_t> operation_order;
    for (std::size_t index = 0; index < input.size(); ++index) operation_order.try_emplace(input[index].edit.operation, index);
    std::map<std::wstring, Row<GenericXmlEdit>> rows;
    std::vector<GenericXmlEdit> selected;
    for (const auto& group : overlapping_edits(input)) {
        const auto& first = input[group.front()].edit;
        if (std::ranges::any_of(group, [&](auto index) { return input[index].edit.key != first.key; })) {
            merge_overlaps(relative, input, group, choices, result, selected);
            continue;
        }
        for (const auto index : group) {
            auto& [source, entry] = input[index];
            auto [position, added] = rows.try_emplace(entry.key);
            auto& row = position->second;
            if (added) row.conflict = entry_conflict(relative, entry.key, entry.label,
                entry.kind == GenericXmlEditKind::append ? std::nullopt : std::optional{entry.base});
            auto candidate = alternative(entry.kind == GenericXmlEditKind::remove ? std::nullopt :
                                                                                   std::optional{entry.value});
            candidate.key += L":" + std::to_wstring(static_cast<int>(entry.kind));
            add_edit(row, std::move(entry), std::move(candidate), source);
        }
    }
    auto independent = select_edits(rows, choices, result);
    selected.insert(selected.end(), std::make_move_iterator(independent.begin()), std::make_move_iterator(independent.end()));
    std::ranges::sort(selected, {}, [&](const auto& edit) { return operation_order.at(edit.operation); });
    return selected.empty() ? std::string{} : serialize_generic_xml_patch(selected);
}

std::string merge_rule_patches(const path& relative, const path& stock, const Sources& sources,
                               const XmlCombinationChoices& choices, XmlCombination& result) {
    std::vector<RulePatch> patches;
    std::vector<std::size_t> owners;
    for (const auto& [index, source] : sources) {
        if (!source.full.empty() || source.fragment.empty()) continue;
        patches.push_back(load_rule_patch(source.fragment, source.fragment.parent_path().parent_path().filename().wstring()));
        owners.push_back(index);
    }
    const auto merged = merge_rules(stock, patches);
    std::vector<RuleChange> selected;
    for (const auto& row : merged.rows) {
        const auto name = rule_field_identifier(row.field);
        auto conflict = entry_conflict(relative, name, name, row.base);
        for (const auto& item : row.contributions) offer(conflict, alternative(item.value), owners.at(item.patch_index));
        const auto index = choose(conflict, choices, result);
        if (index) selected.push_back({row.field, conflict.alternatives[index].label});
    }
    if (selected.empty()) return {};

    return serialize_rule_patch(selected);
}

void merge_file(const path& relative, const path& stock, const Sources& sources,
                const XmlCombinationChoices& choices, XmlCombination& result) {
    const auto name = relative.filename().wstring();
    const auto variant = source_name(name);
    const bool has_stock = regular_file(stock);
    XmlConflict conflict{relative.generic_wstring() + L":file", relative, name,
        {{L"base:file", {}, {}, has_stock}}, 0, 0, true, has_stock};
    std::map<std::wstring, std::string> candidates;
    std::vector<std::size_t> patch_sources;
    std::vector<std::wstring> patch_digests;
    for (const auto& [index, source] : sources) {
        if (source.full.empty()) {
            patch_sources.push_back(index);
            patch_digests.push_back(digest(read_bytes(source.fragment)));
            continue;
        }
        auto bytes = read_bytes(source.full);
        // Keep full replacements byte-for-byte. Declared art files are binary.
        if (variant) read_xml(source.full);
        auto key = L"file:" + digest(bytes);
        candidates.try_emplace(key, std::move(bytes));
        offer(conflict, {std::move(key), {}, {}, true}, index);
    }

    std::wstring patch_key;
    if (!patch_sources.empty()) {
        require(has_stock, "The base XML for a patch is missing: " + location(stock));
        std::ranges::sort(patch_digests);
        patch_key = L"patch:";
        for (const auto& hash : patch_digests) patch_key += hash;
        const auto previous = conflict.proposed;
        for (const auto source : patch_sources) offer(conflict, {patch_key, {}, {}, true, true}, source);
        if (previous && conflict.alternatives[previous].sources.back() > patch_sources.back())
            conflict.proposed = previous;
    }
    const auto index = choose(conflict, choices, result);
    const auto& key = conflict.alternatives[index].key;
    if (index && key != patch_key) result.files.emplace(relative, std::move(candidates.at(key)));
    if (patch_sources.empty()) return;

    std::string patch;
    if (const auto text = relative.parent_path() == L"Data" ? tooltip_xml::classify(name) : std::nullopt) {
        patch = merge_text_patches(relative, stock, text->kind, sources, choices, result);
    } else if (relative == path(L"Data") / L"rules.xml") {
        patch = merge_rule_patches(relative, stock, sources, choices, result);
    } else {
        patch = merge_generic_patches(relative, stock, sources, choices, result);
        if (key == patch_key && !patch.empty()) validate_combined_generic_xml_patch(stock, patch);
    }
    if (key == patch_key && !patch.empty()) result.files.emplace(relative.parent_path() / variant->patch, std::move(patch));
}

} // namespace

bool valid_xml_combination_path(const path& relative) {
    return valid_output_path(relative);
}

bool valid_combination_asset_path(const path& relative) {
    if (!clean_relative_path(relative)) return false;
    const auto parent = lower_ascii(relative.parent_path().generic_wstring());
    const auto extension = lower_ascii(relative.extension().wstring());
    return (parent == L"art" || parent.starts_with(L"art/")) &&
        (extension == L".bh3" || extension == L".tga");
}

bool is_presentation_xml_path(const path& relative) {
    if (lower_ascii(relative.parent_path().generic_wstring()) != L"data") return false;
    const auto name = source_name(lower_ascii(relative.filename().wstring()));
    if (!name) return false;
    const auto end = name->target.rfind(L".xml");
    const auto stem = std::wstring_view(name->target).substr(0, end);
    return stem == L"help" || stem == L"rules_string_lookup" ||
           stem == L"resourcerules_strings" || stem == L"typenames" || stem == L"tooltip_values" ||
           stem == L"soundtypes";
}

bool has_xml_combination_inputs(const path&, const path& package_dir) {
    return !source_files(package_dir).empty() ||
        (plain_directory(package_dir) && regular_file(package_dir / combination_asset_manifest));
}

XmlCombination merge_xml_combination(const path& game_root, std::span<const path> package_dirs,
                                      const XmlCombinationChoices& choices) {
    const Apartment apartment;
    std::map<path, Sources> files;
    for (std::size_t index = 0; index < package_dirs.size(); ++index) {
        for (const auto& [relative, file] : source_files(package_dirs[index])) {
            const auto variant = source_name(relative.filename().wstring()).value();
            auto& source = files[relative.parent_path() / variant.target][index];
            auto& slot = variant.fragment ? source.fragment : source.full;
            require(slot.empty(), "Duplicate case-insensitive XML combination path " + location(file));
            slot = file;
        }
        for (const auto& [relative, file] : declared_assets(package_dirs[index]))
            files[relative][index].full = file;
    }
    XmlCombination result;
    for (const auto& package : package_dirs) {
        const auto metadata = package / L"ronfixes-info.xml";
        if (!std::filesystem::is_regular_file(metadata)) continue;
        const auto source = load_mod_metadata(metadata);
        result.native_features.insert(result.native_features.end(),source.native_features.begin(),source.native_features.end());
    }
    std::ranges::sort(result.native_features);
    result.native_features.erase(std::unique(result.native_features.begin(),result.native_features.end()),result.native_features.end());
    for (const auto& [relative, sources] : files)
        merge_file(relative, game_root / relative, sources, choices, result);
    return result;
}

} // namespace rf::additive_mods

