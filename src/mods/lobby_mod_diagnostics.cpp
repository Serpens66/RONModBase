#include "lobby_mod_diagnostics.hpp"
#include "core/platform.hpp"

#include <algorithm>
#include <map>
#include <set>

namespace rf::mods::lobby_mod_diagnostics {
namespace {
constexpr std::size_t digest_length = 64;
constexpr std::string_view prefix = "1:";
constexpr std::size_t binding_offset = prefix.size();
constexpr std::size_t digest_offset = binding_offset + digest_length;
constexpr std::size_t index_offset = digest_offset + digest_length;
constexpr std::size_t count_offset = index_offset + 1;
constexpr std::size_t complete_offset = count_offset + 1;
constexpr std::size_t header_length = complete_offset + 2;
static_assert(max_chunks <= 9 && max_chunk_bytes > header_length);

int hex_value(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    return -1;
}

bool valid_digest(std::string_view digest) {
    return digest.size() == digest_length &&
        std::ranges::all_of(digest, [](char ch) { return hex_value(ch) >= 0; });
}

std::string hash(std::string_view text) {
    return rf::sha256(std::span(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
}

bool safe_id(std::string_view id) {
    if (id.empty() || id.size() > max_chunk_bytes / 2) return false;
    wchar_t wide[max_chunk_bytes / 2]{};
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, id.data(), static_cast<int>(id.size()),
                                        wide, static_cast<int>(std::size(wide)));
    if (!size) return false;
    return std::ranges::none_of(std::span(wide, size), [](wchar_t ch) {
        return ch < L' ' || (ch >= 0x7f && ch <= 0x9f) || ch == 0x061c ||
            ch == 0x200e || ch == 0x200f || (ch >= 0x2028 && ch <= 0x202e) ||
            (ch >= 0x2066 && ch <= 0x2069);
    });
}

void append_hex(std::string& text, std::string_view id) {
    constexpr std::string_view digits = "0123456789abcdef";
    for (unsigned char ch : id) {
        text += digits[ch >> 4];
        text += digits[ch & 0x0f];
    }
}

std::optional<std::string> parse_id(std::string_view hex) {
    if (hex.empty() || hex.size() % 2 != 0) return {};
    std::string id;
    id.reserve(hex.size() / 2);
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        const auto high = hex_value(hex[i]);
        const auto low = hex_value(hex[i + 1]);
        if (high < 0 || low < 0) return {};
        id += static_cast<char>((high << 4) + low);
    }
    if (!safe_id(id)) return {};
    return id;
}

bool append_record(std::string_view record, Inventory& inventory) {
    if (record.size() <= 1 + digest_length) return false;
    const auto digest = record.substr(1, digest_length);
    auto id = parse_id(record.substr(1 + digest_length));
    if (!id || !valid_digest(digest)) return false;
    std::vector<Entry>* entries{};
    if (record.front() == 'i') entries = &inventory.installed;
    if (record.front() == 'a') entries = &inventory.active;
    if (!entries || std::ranges::find(*entries, *id, &Entry::id) != entries->end()) return false;
    entries->push_back({std::move(*id), std::string(digest)});
    return true;
}

void compare_entries(std::vector<Difference>& result, const std::vector<Entry>& local,
                     const std::vector<Entry>& remote, bool active, bool complete) {
    using Index = std::map<std::string_view, std::string_view, std::less<>>;
    Index local_by_id, remote_by_id;
    for (const auto& entry : local) local_by_id.emplace(entry.id, entry.digest);
    for (const auto& entry : remote) remote_by_id.emplace(entry.id, entry.digest);

    for (const auto& [id, digest] : local_by_id) {
        const auto other = remote_by_id.find(id);
        if (other == remote_by_id.end()) {
            if (complete) result.push_back({std::string(id), Change::missing_remotely, active});
        } else if (digest != other->second) {
            result.push_back({std::string(id), Change::different, active});
        }
    }
    for (const auto& [id, digest] : remote_by_id) {
        if (!local_by_id.contains(id)) result.push_back({std::string(id), Change::missing_locally, active});
    }

    if (!active) return;
    std::vector<std::string_view> local_order, remote_order;
    for (const auto& entry : local) {
        if (remote_by_id.contains(entry.id)) local_order.push_back(entry.id);
    }
    for (const auto& entry : remote) {
        if (local_by_id.contains(entry.id)) remote_order.push_back(entry.id);
    }
    if (local_order.size() != remote_order.size()) return;
    for (std::size_t i = 0; i < local_order.size(); ++i) {
        if (local_order[i] != remote_order[i]) result.push_back({std::string(local_order[i]), Change::order, true});
    }
}
}

std::vector<std::string> encode(std::string_view binding, const Inventory& inventory, std::size_t limit) {
    if (!valid_digest(binding) || !limit || limit > max_chunks) return {};
    std::vector<std::string> chunks(1);
    bool complete = true;

    const auto append = [&](const std::vector<Entry>& entries, char category) {
        std::set<std::string_view> ids;
        for (const auto& [id, digest] : entries) {
            if (!safe_id(id) || !valid_digest(digest) || !ids.insert(id).second) {
                complete = false;
                continue;
            }

            std::string record(1, category);
            record.append(digest);
            append_hex(record, id);
            record += '\n';
            if (record.size() > max_chunk_bytes - header_length) {
                complete = false;
                continue;
            }
            if (chunks.back().size() + record.size() > max_chunk_bytes - header_length) {
                if (chunks.size() == limit) {
                    complete = false;
                    continue;
                }
                chunks.emplace_back();
            }
            chunks.back().append(record);
        }
    };

    append(inventory.installed, 'i');
    append(inventory.active, 'a');

    std::string payload;
    for (const auto& chunk : chunks) payload += chunk;
    std::string header(prefix);
    header.append(binding);
    header += hash(payload);
    // Each chunk carries the payload hash so SDK cache reads cannot mix publications.
    for (std::size_t index = 0; index < chunks.size(); ++index) {
        std::string complete_header = header;
        complete_header += static_cast<char>('0' + index);
        complete_header += static_cast<char>('0' + chunks.size());
        complete_header += complete ? '1' : '0';
        complete_header += '\n';
        chunks[index].insert(0, complete_header);
    }
    return chunks;
}

std::optional<Packet> decode(std::string_view binding, std::span<const std::string> chunks) {
    if (!valid_digest(binding) || chunks.empty() || chunks.size() > max_chunks) return {};
    const std::string_view first = chunks.front();
    if (first.size() < header_length || !first.starts_with(prefix) ||
        first.substr(binding_offset, digest_length) != binding) return {};
    const auto digest = first.substr(digest_offset, digest_length);
    if (!valid_digest(digest) || (first[complete_offset] != '0' && first[complete_offset] != '1')) return {};
    const auto count = static_cast<std::size_t>(first[count_offset] - '0');
    if (!count || count > chunks.size()) return {};

    std::string payload;
    for (std::size_t index = 0; index < count; ++index) {
        const std::string_view chunk = chunks[index];
        if (chunk.size() < header_length || chunk.size() > max_chunk_bytes ||
            chunk.substr(0, index_offset) != first.substr(0, index_offset) ||
            chunk[index_offset] != static_cast<char>('0' + index) ||
            chunk[count_offset] != first[count_offset] || chunk[complete_offset] != first[complete_offset] ||
            chunk[complete_offset + 1] != '\n') return {};
        payload += chunk.substr(header_length);
    }
    if (hash(payload) != digest) return {};

    Packet packet{{}, first[complete_offset] == '1'};
    std::string_view records = payload;
    while (!records.empty()) {
        const auto newline = records.find('\n');
        if (newline == std::string::npos || !append_record(records.substr(0, newline), packet.inventory)) return {};
        records.remove_prefix(newline + 1);
    }
    return packet;
}

std::vector<Difference> compare(const Inventory& local, const Packet& peer) {
    std::vector<Difference> result;
    compare_entries(result, local.installed, peer.inventory.installed, false, peer.complete);
    compare_entries(result, local.active, peer.inventory.active, true, peer.complete);
    return result;
}

std::vector<Difference> lobby_summary(std::span<const Difference> differences) {
    std::map<std::string, const Difference*, std::less<>> by_mod;
    const auto priority = [](const Difference& difference) {
        if (!difference.active) return 0;
        if (difference.id.starts_with("state:")) return 2;
        return difference.change == Change::order ? 3 : 1;
    };
    for (const auto& difference : differences) {
        // Registration entries describe the same package as declared content.
        const auto key = difference.id.starts_with("state:")
            ? "declared:" + difference.id.substr(6) : difference.id;
        const auto [position, inserted] = by_mod.try_emplace(key, &difference);
        if (!inserted && priority(difference) < priority(*position->second))
            position->second = &difference;
    }

    std::vector<Difference> result;
    result.reserve(by_mod.size());
    for (const auto& [key, difference] : by_mod) result.push_back(*difference);
    return result;
}

}
