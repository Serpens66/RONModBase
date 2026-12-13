#pragma once

#include "rules.hpp"

namespace rf::additive_mods {

enum class GenericXmlEditKind { set, replace, append, remove };

struct GenericXmlEdit {
    std::wstring key;
    std::wstring label;
    std::wstring base;
    std::wstring value;
    std::wstring operation;
    GenericXmlEditKind kind{};
};

std::vector<GenericXmlEdit> load_generic_xml_patch(const std::filesystem::path& base,
                                                  const std::filesystem::path& patch);
std::string serialize_generic_xml_patch(std::span<const GenericXmlEdit> edits);
void validate_combined_generic_xml_patch(const std::filesystem::path& base, std::string_view xml);
std::string apply_generic_xml_patch(const std::filesystem::path& base, const std::filesystem::path& patch);
bool generic_xml_edits_overlap(const GenericXmlEdit& left, const GenericXmlEdit& right) noexcept;

}
