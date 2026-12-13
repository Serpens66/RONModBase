#include "updates.hpp"

#include "fixes/additive_mods/rules.hpp"
#include <windows.h>
#include <winhttp.h>
#include <algorithm>
#include <array>
#include <memory>
#include <stdexcept>

namespace rf::updates {
namespace {
constexpr std::size_t response_limit = 1024 * 1024;
constexpr std::size_t tag_limit = 80;

constexpr bool alphanumeric(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

bool valid_repository(std::string_view repository) {
    const auto slash = repository.find('/');
    if (slash == repository.npos || slash == 0 || slash > 39) return false;
    const auto owner = repository.substr(0, slash);
    const auto name = repository.substr(slash + 1);
    return alphanumeric(owner.front()) && alphanumeric(owner.back()) &&
        std::ranges::all_of(owner, [](char c) { return alphanumeric(c) || c == '-'; }) &&
        !name.empty() && name.size() <= 100 && name != "." && name != ".." &&
        std::ranges::all_of(name, [](char c) { return alphanumeric(c) || c == '-' || c == '_' || c == '.'; });
}

std::wstring wide_ascii(std::string_view value) { return {value.begin(), value.end()}; }

std::wstring releases(std::string_view repository) {
    return L"https://github.com/" + wide_ascii(repository) + L"/releases";
}

// The response is untrusted. Extract only the top-level release fields, skipping nested
// objects such as assets and authors. Keep the nesting and response size bounded.
class Json {
    std::string_view rest_;

    [[noreturn]] static void invalid() { throw std::runtime_error("Invalid GitHub release response"); }

    char peek() {
        const auto first = rest_.find_first_not_of(" \t\r\n");
        rest_.remove_prefix(first == rest_.npos ? rest_.size() : first);
        return rest_.empty() ? '\0' : rest_.front();
    }

    bool take(char c) {
        if (peek() != c) return false;
        rest_.remove_prefix(1);
        return true;
    }

    void expect(char c) {
        if (!take(c)) invalid();
    }

    std::string_view string() {
        expect('"');
        const auto value = rest_;
        for (std::size_t i = 0; i < value.size(); ++i) {
            const auto c = static_cast<unsigned char>(value[i]);
            if (c == '"') {
                rest_.remove_prefix(i + 1);
                return value.substr(0, i);
            }
            if (c < 32) invalid();
            if (c != '\\') continue;
            if (++i == value.size()) invalid();
            if (value[i] == 'u') {
                if (value.size() - i < 5 ||
                    value.substr(i + 1, 4).find_first_not_of("0123456789abcdefABCDEF") != value.npos)
                    invalid();
                i += 4;
            } else if (std::string_view("\"\\/bfnrt").find(value[i]) == value.npos) invalid();
        }
        invalid();
    }

    std::string_view atom() {
        peek();
        const auto end = rest_.find_first_of(" \t\r\n,]}");
        const auto value = rest_.substr(0, end);
        if (value.empty()) invalid();
        rest_.remove_prefix(value.size());
        return value;
    }

    auto boolean() {
        const auto value = atom();
        if (value == "true") return true;
        if (value == "false") return false;
        invalid();
    }

    template<class Inspect>
    void object(Inspect inspect) {
        expect('{');
        if (take('}')) return;
        do {
            const auto key = string();
            expect(':');
            inspect(key);
        } while (take(','));
        expect('}');
    }

    void skip(unsigned depth) {
        if (depth == 64) invalid();
        switch (peek()) {
        case '{':
            object([&](auto) { skip(depth + 1); });
            break;
        case '[':
            expect('[');
            if (take(']')) break;
            do { skip(depth + 1); } while (take(','));
            expect(']');
            break;
        case '"':
            string();
            break;
        default: {
            const auto value = atom();
            if (value != "true" && value != "false" && value != "null" &&
                value.find_first_not_of("0123456789-+.eE") != value.npos)
                invalid();
        }
        }
    }

public:
    explicit Json(std::string_view text) : rest_(text) {}

    std::string_view stable_tag() {
        std::string_view tag;
        bool have_tag = false, have_draft = false, have_prerelease = false;
        object([&](auto key) {
            if (key == "tag_name") {
                if (have_tag) invalid();
                have_tag = true;
                tag = string();
            } else if (key == "draft") {
                if (have_draft || boolean()) invalid();
                have_draft = true;
            } else if (key == "prerelease") {
                if (have_prerelease || boolean()) invalid();
                have_prerelease = true;
            } else {
                skip(0);
            }
        });
        peek();
        if (!rest_.empty() || !have_tag || !have_draft || !have_prerelease ||
            tag.empty() || tag.size() > tag_limit)
            invalid();
        return tag;
    }
};

struct HttpCloser {
    void operator()(void* handle) const noexcept { WinHttpCloseHandle(handle); }
};
using HttpHandle = std::unique_ptr<void, HttpCloser>;

void require_http(bool success) {
    if (!success) throw std::runtime_error("GitHub update request failed");
}

struct HttpResponse {
    DWORD status{};
    std::string body;
};

HttpResponse request_release(std::string_view repository) {
    const HttpHandle session(WinHttpOpen(L"RONModBase Update Check", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    require_http(session && WinHttpSetTimeouts(session.get(), 2500, 2500, 3500, 3500));
    const HttpHandle connection(WinHttpConnect(session.get(), L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0));
    require_http(connection != nullptr);
    const auto path = L"/repos/" + wide_ascii(repository) + L"/releases/latest";
    const HttpHandle request(WinHttpOpenRequest(connection.get(), L"GET", path.c_str(), nullptr,
                                               WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                               WINHTTP_FLAG_SECURE));
    DWORD disabled = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    require_http(request && WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE,
                                            &disabled, sizeof(disabled)));
    constexpr auto headers = L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2026-03-10\r\n";
    require_http(WinHttpSendRequest(request.get(), headers, static_cast<DWORD>(-1),
                                  WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                 WinHttpReceiveResponse(request.get(), nullptr));

    HttpResponse result;
    DWORD size = sizeof(result.status);
    require_http(WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &result.status, &size,
                                    WINHTTP_NO_HEADER_INDEX) != FALSE);
    if (result.status != 200) return result;

    std::array<char, 8192> buffer;
    const auto deadline = GetTickCount64() + 5000;
    for (;;) {
        DWORD received{};
        require_http(GetTickCount64() <= deadline &&
            WinHttpReadData(request.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &received));
        if (!received) break;
        require_http(received <= response_limit - result.body.size());
        result.body.append(buffer.data(), received);
    }
    return result;
}
}

Result assess_github(std::string_view repository, std::string_view installed, unsigned status,
                     std::string_view body, bool german) {
    if (!valid_repository(repository))
        return {german ? L"Ungültige GitHub-Quelle." : L"Invalid GitHub source.", {}};
    if (status == 404)
        return {german ? L"Keine öffentliche stabile Veröffentlichung gefunden."
                       : L"No public stable release found.", releases(repository)};
    if (status == 403 || status == 429)
        return {german ? L"GitHub begrenzt oder verweigert die Anfrage."
                       : L"GitHub limited or denied the request.", releases(repository)};
    if (status != 200)
        return {german ? L"GitHub-Updateprüfung fehlgeschlagen."
                       : L"GitHub update check failed.", releases(repository)};

    try {
        if (body.size() > response_limit || installed.size() > tag_limit)
            throw std::runtime_error("Version response limit");
        const auto tag = Json(body).stable_tag();
        const auto version = tag.starts_with('v') ? tag.substr(1) : tag;
        const auto offered = additive_mods::parse_mod_version(version);
        const auto current = additive_mods::parse_mod_version(installed);
        if (version.substr(0, version.find('+')).find('-') != version.npos)
            throw std::runtime_error("Stable release has a prerelease tag");
        if (offered > current) {
            return {(german ? L"Update verfügbar: " : L"Update available: ") + wide_ascii(version),
                    releases(repository) + L"/tag/" + wide_ascii(tag)};
        }
        if (offered < current)
            return {german ? L"Installierte Version ist neuer." : L"Installed version is newer.", {}};
        return {german ? L"Auf dem neuesten Stand." : L"Up to date.", {}};
    } catch (const std::runtime_error&) {
        return {german ? L"Veröffentlichung oder Version konnte nicht ausgewertet werden."
                       : L"The release or version could not be read.", releases(repository)};
    }
}

Result check_github(std::string_view repository, std::string_view installed, bool german) {
    if (!valid_repository(repository)) return assess_github(repository, installed, 0, {}, german);
    try {
        const auto response = request_release(repository);
        return assess_github(repository, installed, response.status, response.body, german);
    } catch (const std::runtime_error&) {
        return {german ? L"GitHub nicht erreichbar. Erneut versuchen."
                       : L"Could not reach GitHub. Try again.", releases(repository)};
    }
}

std::wstring homepage(std::string_view url) {
    constexpr std::string_view scheme = "https://";
    if (url.size() > 2048 || !url.starts_with(scheme) ||
        !std::ranges::all_of(url, [](char c) {
            return alphanumeric(c) || std::string_view(":/?#[]@!$&'()*+,;=._~-%").find(c) !=
                std::string_view::npos;
        })) return {};
    const auto after_scheme = url.substr(scheme.size());
    const auto host = after_scheme.substr(0, after_scheme.find_first_of("/?#"));
    if (host.empty() || !alphanumeric(host.front()) || !alphanumeric(host.back()) ||
        !std::ranges::all_of(host, [](char c) { return alphanumeric(c) || c == '-' || c == '.'; })) return {};
    return wide_ascii(url);
}
}
