#include "launcher/updates.hpp"

#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
}

int main() {
    using rf::updates::assess_github;
    constexpr auto repository = "Serpens66/RoNFixes";
    constexpr auto release = R"({
        "assets":[{"tag_name":"v99.0.0","preview":[true, null, 2.5e4]}],
        "body":"Escaped \"quote\" } and Unicode \u1234",
        "html_url":"https://other.invalid",
        "tag_name":"v0.10.0",
        "draft":false,
        "prerelease":false
    })";
    try {
        const auto update = assess_github(repository, "0.9.9", 200, release);
        require(update.text == L"Update available: 0.10.0", "SemVer compares numeric parts");
        require(update.link == L"https://github.com/Serpens66/RoNFixes/releases/tag/v0.10.0",
                "release link is constructed from the validated repository and tag");
        require(assess_github(repository, "0.10.0+build", 200, release).link.empty(),
                "equal precedence does not offer an update");
        require(assess_github(repository, "1.0.0", 200, release).link.empty(),
                "an older release does not offer an update");
        require(assess_github(repository, "0.10.0-rc.1", 200, release).link == update.link,
                "stable release takes precedence over an installed prerelease");
        require(assess_github(repository, "0.9.9", 404, {}).text == L"No public stable release found.",
                "missing release is reported separately");
        require(assess_github(repository, "0.9.9", 429, {}).text ==
                    L"GitHub limited or denied the request.",
                "rate limits are reported separately");
        require(assess_github(repository, "0.9.9", 503, {}).text == L"GitHub update check failed.",
                "server failures are reported");

        for (const auto invalid : {
                R"({"tag_name":"v1.0.0","draft":true,"prerelease":false})",
                R"({"tag_name":"v1.0.0","draft":false,"prerelease":true})",
                R"({"tag_name":"v1.0.0-rc.1","draft":false,"prerelease":false})",
                R"({"tag_name":"version-1","draft":false,"prerelease":false})",
                R"({"tag_name":"v1.0.0","draft":false,"prerelease":false,"tag_name":"v2.0.0"})",
                R"({"tag_name":"v1.0.0","draft":false,"prerelease":false,})",
                R"({"tag_name":"v1.0.0","draft":false,"prerelease":false}additional)"}) {
            require(assess_github(repository, "0.9.9", 200, invalid).link ==
                        L"https://github.com/Serpens66/RoNFixes/releases",
                    "invalid release only links to the repository release list");
        }
        require(assess_github("owner/../../bad", "0.9.9", 200, release).link.empty(),
                "invalid repository cannot provide a URL");
        require(rf::updates::homepage("https://www.moddb.com/mods/mod").starts_with(L"https://"),
                "manual HTTPS homepage");
        for (const auto invalid : {"file:///C:/test", "https://trusted.invalid@other.invalid/",
                                   "https://trusted.invalid\\@other.invalid/", " https://example.com",
                                   "https:///example.com"}) {
            require(rf::updates::homepage(invalid).empty(), "reject ambiguous or unsupported homepage");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
