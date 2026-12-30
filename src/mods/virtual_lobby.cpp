#include "virtual_lobby.hpp"
#include "virtual_cache.hpp"
#include <set>
#include <stdexcept>

namespace rf::mod_settings {
namespace {
std::string hash(std::string_view text) {
    return sha256({reinterpret_cast<const std::uint8_t*>(text.data()),text.size()});
}
void field(std::string& record, std::string_view value) {
    record += std::to_string(value.size()) + ":";
    record.append(value);
}
bool valid(std::string_view digest) {
    return digest.size() == 64 && digest.find_first_not_of("0123456789abcdef") == digest.npos;
}
}

std::string VirtualLobbyPlan::bind(std::string_view session) const {
    if (digest.empty()) return std::string(session);
    if (!valid(digest) || !valid(session)) throw std::runtime_error("Invalid virtual XML session");
    return hash("RONModBase-virtual-xml-session-v1\n" + std::string(session) + digest);
}

mods::lobby_fingerprint::Status VirtualLobbyPlan::gate(mods::lobby_fingerprint::Status status) const noexcept {
    using mods::lobby_fingerprint::Status;
    return blocked() && status == Status::matched ? Status::local_error : status;
}

VirtualLobbyPlan plan_virtual_lobby(std::span<const VirtualRules> snapshot,
                                    std::span<const mods::ActivePackage> active,
                                    std::string_view language) {
    if (snapshot.empty()) return {};
    const auto suffix = language == "de" ? L".7" : language == "es" ? L".10" :
                        language == "fr" ? L".12" : language == "it" ? L".16" : L"";
    std::string contract = "RONModBase-virtual-xml-plan-v1\n";
    std::set<std::string> seen;
    // Match by local root, serialize only portable data in native precedence order.
    // The existing active inventory still covers physical overlays and patches.
    for (const auto& candidate : active) {
        auto root = candidate.root.lexically_normal();
        if (root.has_relative_path() && root.filename().empty()) root = root.parent_path();
        for (const auto& rules : snapshot) {
            if (rules.mode != PilotMode::solo) continue;
            const bool same = CompareStringOrdinal(root.c_str(),-1,rules.package.c_str(),-1,TRUE) == CSTR_EQUAL;
            if (!same) {
                // Workshop can move between libraries. A stale path must not
                // silently turn the selected item into an ordinary package.
                if (candidate.workshop_id && rules.package.filename() == std::to_wstring(candidate.workshop_id) &&
                    rules.package.parent_path().filename() == L"287450")
                    throw std::runtime_error("Virtual Workshop item moved. Restart with its current directory.");
                continue;
            }
            if (!seen.insert(rules.manifest.id).second || !valid(rules.digest))
                throw std::runtime_error("Ambiguous virtual XML plan");
            rules.verify_source();
            field(contract,rules.manifest.id);
            field(contract,std::to_string(candidate.workshop_id));
            field(contract,rules.digest);
            std::size_t count{};
            for (const auto& base : rules.files) {
                if (base.source.extension() != L".xml") continue;
                auto localized = base.source;
                localized += suffix;
                const auto variant = rules.find(localized);
                const auto& file = variant ? *variant : base;
                if (!file.output || !file.output->reader || !valid(file.output->hash))
                    throw std::runtime_error("Missing pinned virtual XML output");
                field(contract,utf8(file.source.filename().native()));
                field(contract,file.output->hash);
                ++count;
            }
            if (!count) throw std::runtime_error("Empty virtual XML plan");
            field(contract,{});
        }
    }
    return seen.empty() ? VirtualLobbyPlan{} : VirtualLobbyPlan{hash(contract)};
}
}
