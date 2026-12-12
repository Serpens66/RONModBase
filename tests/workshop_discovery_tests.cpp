#include "mods/workshop_discovery.hpp"

#include <iostream>
#include <stdexcept>

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
}

int main() try {
    using namespace rf::workshop;
    require(install_ready(1 | 4), "Ready subscribed item");
    require(!install_ready(4), "Cached but unsubscribed");
    require(!install_ready(1), "Subscribed but unavailable on disk");
    for (auto flag : {2, 8, 16, 32})
        require(!install_ready(1 | 4 | flag), "Legacy, outdated, downloading or pending item");

    const auto first = item_from_install_path(123, R"(E:\Steam\steamapps\workshop\content\287450\123)");
    require(first && first->id == "123" && first->folder.root_name() == L"E:", "Default Steam library");
    const auto second = item_from_install_path(9876543210, "Q:/Games/Gro\xC3\x9F/SteamApps/Workshop/Content/287450/9876543210/");
    require(second && second->id == "9876543210" && second->folder.root_name() == L"Q:", "Steam library on another drive");
    require(second->folder.native().find(L"Gro\u00DF") != std::wstring::npos, "UTF-8 library name");

    require(!item_from_install_path(0, "D:/steamapps/workshop/content/287450/0"), "Missing ID");
    require(!item_from_install_path(123, "D:/steamapps/workshop/content/287450/1234"), "Mismatched ID");
    require(!item_from_install_path(123, "D:/steamapps/workshop/content/346110/123"), "Wrong app");
    require(!item_from_install_path(123, "steamapps/workshop/content/287450/123"), "Relative path");
    require(!item_from_install_path(123, "D:/steamapps/workshop/content/287450/other/../123"), "Dot traversal");
    require(!item_from_install_path(123, std::string_view("D:/mods/123\0hidden", 18)), "Embedded NUL");
    require(!item_from_install_path(123, "D:/\xC3/steamapps/workshop/content/287450/123"), "Invalid UTF-8");
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
