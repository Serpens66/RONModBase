#pragma once

#include <iosfwd>
#include <string>
#include <vector>

namespace rf::automatic_scripts {

struct Entry {
    std::string path; // Local UTF-8 path. An empty path represents the game's script.
    bool enabled{};
    bool run_while_paused{};
    bool operator==(const Entry&) const = default;
};

using Order = std::vector<Entry>;

void add(Order& order, Entry entry);
void complete(Order& order);
void read_entry(std::istream& line, Order& order);
void write_entry(std::ostream& out, const Entry& entry);

}
