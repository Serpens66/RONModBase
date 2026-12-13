#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace rf::tooltip_templates {

namespace detail {

inline bool space(wchar_t character) noexcept {
    return character == L' ' || character == L'\t' || character == L'\r' ||
           character == L'\n' || character == L'\u00a0';
}

inline bool digit(wchar_t character) noexcept {
    return character >= L'0' && character <= L'9';
}

struct Number {
    std::size_t begin{};
    std::size_t end{};
};

inline std::uint64_t fingerprint(std::wstring_view text) noexcept {
    // All supported templates are small. Leave unusually long text to Vanilla.
    if (text.size() > 4096) return 0;
    // Normalize XML whitespace only. Existing numbers are part of the match.
    std::uint64_t result = 14695981039346656037ull;
    bool pending_space = false;
    bool has_text = false;
    auto add = [&](wchar_t character) {
        result = (result ^ static_cast<std::uint16_t>(character)) * 1099511628211ull;
    };
    for (const auto character : text) {
        if (space(character)) {
            pending_space = has_text;
            continue;
        }
        if (pending_space) add(L' ');
        add(character);
        pending_space = false;
        has_text = true;
    }
    return result;
}

template <std::size_t Count>
std::optional<std::array<Number, Count>> numbers(std::wstring_view text, bool percentages) {
    std::array<Number, Count> result{};
    std::size_t count = 0;
    for (std::size_t pos = 0; pos < text.size(); ++pos) {
        // Native tags such as #ICON22 and $NUMBER2 must stay part of the signature.
        if (pos && !space(text[pos - 1]) && text[pos - 1] != L'+') continue;
        auto end = pos + (text[pos] == L'-' ? 1 : 0);
        const auto first_digit = end;
        while (end < text.size() && digit(text[end])) ++end;
        if (end == first_digit) continue;
        auto signature_end = end;
        if (percentages) {
            while (signature_end < text.size() && space(text[signature_end])) ++signature_end;
            if (signature_end == text.size() || text[signature_end] != L'%') continue;
        }
        if (count == Count) return {};
        result[count++] = {pos, end};
        pos = end - 1;
    }
    if (count != Count) return {};
    return result;
}

} // namespace detail

inline std::optional<std::wstring> capitalism(std::wstring_view description) {
    switch (detail::fingerprint(description)) {
    case 0xbb1d1194a166646bull: // en, string lookup
    case 0x0a060a5ceea1352bull: // en, rules
    case 0x252c189cc100b8b7ull: // de
    case 0xbf1c9dbba83ad95full: // fr
    case 0xfbd4afe9b451d03aull: // fr, alternate stock entry
    case 0x6fd774af5ed97bafull: // it
    case 0x5a1c78c6b32f5119ull: // it, alternate stock entry
    case 0xc36dad905e994cbfull: // Serp_besser, en
    case 0x730e8e733e66c091ull: { // Serp_besser, de
        const auto positions = detail::numbers<2>(description, false);
        if (!positions) return {};
        std::wstring replacement(description);
        const auto& income = (*positions)[0];
        const auto& gift = (*positions)[1];
        replacement.replace(gift.begin, gift.end - gift.begin, L"$NUMBER1");
        replacement.replace(income.begin, income.end - income.begin, L"$NUMBER0");
        return replacement;
    }
    case 0x042ea41989fa2973ull: // es
    case 0x0aa8c00309bd1408ull: // es, alternate stock entry
        return L"Recibes +$NUMBER0 de ingresos de petróleo y $NUMBER1 unidades de petróleo. "
               L"Recibes al patriota CEO, un general que también aporta bonificaciones de defensa, alcance y curación.";
    default:
        return {};
    }
}

inline std::optional<std::wstring> wonder_text(std::wstring_view help_key, std::wstring_view text) {
    const auto signature = detail::fingerprint(text);
    bool established_clause = false;
    if (help_key == L"BUILDINGS/PYRAMIDS") {
        established_clause = signature == 0xc30f49501ab06f5bull || // en
                             signature == 0x2a909d77935b4091ull || // Serp_besser, de
                             signature == 0x4a1f0376449f471dull || // CBP XML only, en
                             signature == 0x31aa8e68a5a8f72bull;   // CBP XML only, de
    } else if (help_key == L"BUILDINGS/HANGINGGARDENS") {
        established_clause = signature == 0x609cf29b92155431ull || // en
                             signature == 0x642b4166d9a93202ull || // de
                             signature == 0x049f40b7f9b97ba3ull || // es
                             signature == 0xeb3815317a2e3441ull || // fr
                             signature == 0xff3f39fc0c0a975full || // it
                             signature == 0x9cd66023b290d437ull || // Serp_besser, de
                             signature == 0xf8375cb3daf9ac0cull || // CBP XML only, en
                             signature == 0x386b8802effee893ull;   // CBP XML only, de
    }
    if (!established_clause) return {};
    const auto positions = detail::numbers<1>(text, true);
    if (!positions) return {};
    std::wstring replacement(text);
    const auto& number = positions->front();
    replacement.replace(number.begin, number.end - number.begin, L"$NUMBER4");
    return replacement;
}

struct WonderTemplate {
    bool recognized{};
    const wchar_t* added_line{};
};

inline WonderTemplate wonder_template(std::wstring_view help_key, std::wstring_view text) noexcept {
    const auto signature = detail::fingerprint(text);
    if (help_key == L"BUILDINGS/HANGINGGARDENS") {
        switch (signature) {
        case 0x32d1d85a17f67aeeull: // en
        case 0x70d99b7cb24c7b50ull: // de
        case 0x85b0219982de19dbull: // es
        case 0x4a738b52d9e7b612ull: // fr
        case 0x9ba60f400d5b20dcull: // it
        case 0x592bbcfbe2d7dec7ull: // Serp_besser, de
        case 0x8e7f6a4259140de7ull: // CBP XML only, en
        case 0x26222b9b1efbf5e9ull: return {true}; // CBP XML only, de
        default: return {};
        }
    }
    if (help_key != L"BUILDINGS/PYRAMIDS") return {};
    switch (signature) {
    case 0x07b5be63af70b531ull: // en
    case 0xb991b4fa18948e51ull: // Serp_besser, de
    case 0x806c0a30ede58f43ull: // CBP XML only, en
    case 0x7b9032c362158214ull: return {true}; // CBP XML only, de
    case 0x723bec7fa53c6122ull: return {true, L"Der Bau von Städten kostet $NUMBER4 % weniger."};
    case 0x688d6fedfd8ffc45ull: return {true, L"Las ciudades cuestan un $NUMBER4 % menos."};
    case 0xb7ec6bce34f7f8b2ull: return {true, L"La construction des cités coûte $NUMBER4 % moins cher."};
    case 0xd2d0d823b955f109ull: return {true, L"Costruire città costa il $NUMBER4% in meno."};
    default: return {};
    }
}

} // namespace rf::tooltip_templates
