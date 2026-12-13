#pragma once

#include <string>
#include <string_view>

namespace rf::updates {
struct Result {
    std::wstring text;
    std::wstring link;
};

// Only public GitHub repositories with an owner/name identifier are queried.
Result check_github(std::string_view repository, std::string_view installed, bool german = false);
Result assess_github(std::string_view repository, std::string_view installed, unsigned status,
                     std::string_view body, bool german = false);
std::wstring homepage(std::string_view url);
}
