#include "automatic_scripts.hpp"
#include "platform.hpp"

#include <algorithm>
#include <iomanip>
#include <istream>
#include <ostream>
#include <stdexcept>
#include <utility>

namespace rf::automatic_scripts {
namespace {
std::filesystem::path local_path(const std::string& value) {
    return std::filesystem::path(std::u8string(value.begin(), value.end())).lexically_normal();
}
}

void add(Order& order, Entry entry) {
    const auto path = local_path(entry.path);
    if (entry.path.empty()) {
        if (entry.enabled || entry.run_while_paused)
            throw std::runtime_error("Invalid game-script placeholder");
    } else if (std::ranges::any_of(entry.path, [](unsigned char ch) { return ch < 32; }) ||
               !path.is_absolute() || CompareStringOrdinal(path.extension().c_str(), -1, L".bhs", -1, TRUE) != CSTR_EQUAL) {
        throw std::runtime_error("Expected an absolute BHS path");
    }
    if (std::ranges::any_of(order, [&](const Entry& existing) {
            return CompareStringOrdinal(local_path(existing.path).c_str(), -1, path.c_str(), -1, TRUE) == CSTR_EQUAL;
        })) throw std::runtime_error("Duplicate BHS entry");
    entry.path = utf8(path.native());
    order.push_back(std::move(entry));
}

void complete(Order& order) {
    if (order.empty()) {
        order.emplace_back(); // Existing profiles start with the game's script first.
    } else if (std::ranges::find(order, "", &Entry::path) == order.end()) {
        throw std::runtime_error("Missing game-script placeholder");
    }
}

void read_entry(std::istream& line, Order& order) {
    std::string name;
    if (!(line >> name)) throw std::runtime_error("Invalid BHS entry");
    if (name == "game") {
        add(order, {});
        return;
    }
    Entry entry;
    std::string pause;
    if ((name != "0" && name != "1") || !(line >> pause) || (pause != "0" && pause != "1") ||
        (line >> std::ws).peek() != '"' || !(line >> std::quoted(entry.path)) || entry.path.empty())
        throw std::runtime_error("Invalid BHS entry");
    entry.enabled = name == "1";
    entry.run_while_paused = pause == "1";
    add(order, std::move(entry));
}

void write_entry(std::ostream& out, const Entry& entry) {
    if (entry.path.empty()) out << "game";
    else out << (entry.enabled ? '1' : '0') << ' ' << (entry.run_while_paused ? '1' : '0')
             << ' ' << std::quoted(entry.path);
}

}
