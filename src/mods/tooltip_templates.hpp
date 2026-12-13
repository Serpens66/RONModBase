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


struct TextReplacement {
    std::wstring_view before;
    std::wstring_view after;
};

struct LocalizedExpansion {
    std::uint64_t forbidden_city;
    std::uint64_t porcelain;
    std::uint64_t red_fort;
    std::uint64_t red_fort_ctw;
    std::uint64_t dutch;
    std::uint64_t socialism;
    TextReplacement forbidden_city_income;
    TextReplacement porcelain_income;
    TextReplacement dutch_interest;
};

// Each signature covers the whole stock entry, even when only one clause changes.
inline constexpr LocalizedExpansion expansions[]{
    {0x89c5990b39c47b9bull, 0xec4247bfc4361882ull, 0x56c88ad092f894afull,
     0x976f2a34cd65cf66ull, 0x44475e2efd53ba14ull, 0x15e71241627a013eull,
     {L"Gives +50 #ICON1 Food and #ICON2 Timber instead of the usual +10/+10.",
      L"Gives +$NUMBER2 of each resource for which cities have base income. At 0, the normal city amounts apply."},
     {L"Increases your income from rare resources (in your territory) and Markets by $NUMBER2%",
      L"Increases income from rare resources in your territory by $NUMBER2% and Market Wealth by $NUMBER3%."},
     {L"by 50.", L"by $NUMBER7."}},
    {0xb4094ef520694244ull, 0x97b3493adf151280ull, 0x72fe83d636b1614cull,
     0x7f46304f793db20bull, 0xbfc4d2393e1fc12cull, 0x55c76c68f444d113ull,
     {L"Gibt +50 #ICON1 Nahrung und #ICON2 Holz anstelle der üblichen +10/+10.",
      L"Liefert +$NUMBER2 je Rohstoff mit städtischem Grundeinkommen. Bei 0 gelten die üblichen Stadtwerte."},
     {L"Erhöht Ihr Einkommen aus seltenen Ressourcen in Ihrem Gebiet und von Marktplätzen um $NUMBER2\u00a0%",
      L"Erhöht das Einkommen aus seltenen Ressourcen im eigenen Gebiet um $NUMBER2 % und den Reichtumsertrag der Marktplätze um $NUMBER3 %."},
     {L"um 50 überschreiten.", L"um $NUMBER7 überschreiten."}},
    {0xedfd8282410f06f5ull, 0xc457044069c27a23ull, 0x4dcfad2d07322e40ull,
     0x7c03127343e8411aull, 0xa781da13fd51e2b5ull, 0x58e3a1b569f24368ull,
     {L"Da +50 #ICON1 de Comida y #ICON2 de Madera en lugar de los +10/+10 habituales.",
      L"Otorga +$NUMBER2 de cada recurso que las ciudades generan como ingreso básico. Con 0 se aplican los valores normales de la ciudad."},
     {L"Aumentan los ingresos por recursos raros (en tu territorio) y mercados en un $NUMBER2%",
      L"Aumenta un $NUMBER2% los ingresos de los recursos raros en tu territorio y un $NUMBER3% la riqueza de los mercados."},
     {L"no pueden superar el límite de comercio en 50.", L"pueden superar el límite de comercio en $NUMBER7."}},
    {0xfe23cba2df0552dcull, 0x7ff1160bad13ce9eull, 0x31ef84fc1f5872afull,
     0xa37010b2e28d38aaull, 0xf9530c5bb7a0e684ull, 0xb3a5512e40b03347ull,
     {L"Donne +50 #ICON1 Nourriture et #ICON2 Bois à la place du +10/+10 habituel.",
      L"Fournit +$NUMBER2 pour chaque ressource produite de base par les villes. À 0, les valeurs normales des villes s’appliquent."},
     {L"Augmente vos revenus des ressources rares (dans votre territoire) et des marchés de $NUMBER2%",
      L"Augmente de $NUMBER2 % le revenu des ressources rares sur votre territoire et de $NUMBER3 % la richesse des marchés."},
     {L"par 50.", L"de $NUMBER7."}},
    {0xf0af61798d963d15ull, 0x84b7c5849836afffull, 0x7b6a00a650115cc9ull,
     0x95bb4445bc3d573cull, 0x88228830695b5730ull, 0x24a1a32bba790f1aull,
     {L"Fornisce +50 #ICON1 unità di Cibo e #ICON2 unità di Legname invece dei soliti +10/+10.",
      L"Fornisce +$NUMBER2 per ogni risorsa che le città producono come reddito base. Con 0 si applicano i normali valori delle città."},
     {L"Aumenta del $NUMBER2% le entrate ottenute da mercati e risorse rare nel tuo territorio",
      L"Aumenta del $NUMBER2% il reddito delle risorse rare nel tuo territorio e del $NUMBER3% la ricchezza dei mercati."},
     {L"massimo di 50.", L"massimo di $NUMBER7."}},
};


struct NationExpansion {
    std::uint64_t british;
    std::uint64_t iroquois;
    std::uint64_t americans;
    std::uint64_t americans_ctw;
    TextReplacement fishing_boats;
    TextReplacement land_upgrades;
    TextReplacement land_upgrades_ctw;
};

inline constexpr NationExpansion nation_expansions[]{
    {0xa15188fd07f1daa5ull, 0x68440ef2cd744ed2ull, 0xdd1598bc176645eaull, 0xd4aa60f20de0cbd9ull,
     {L"Get one free Fishing Boat whenever you build a new Dock.", L"Free Fishing Boats per new Dock: $NUMBER8."},
     {L"25% cheaper military ground unit upgrades.", L"Military ground unit upgrades are $NUMBER8% cheaper."},
     {L"20% cheaper military unit upgrades.", L"Military ground unit upgrades are $NUMBER8% cheaper."}},
    {0x47f701992ddeb094ull, 0xdc94efa7552f7e69ull, 0xf5e01307b33a6eefull, 0x797121061bec4cceull,
     {L"Schiffe werden $NUMBER1\u00a0% schneller gebaut.",
      L"Schiffe werden $NUMBER1 % schneller gebaut. Kostenlose Fischerboote pro neuem Dock: $NUMBER8."},
     {L"25% billigere Boden-Kampfeinheiten und Upgrades.", L"Verbesserungen militärischer Bodeneinheiten kosten $NUMBER8 % weniger."},
     {L"20% billigere Kampfeinheiten und Upgrades.", L"Verbesserungen militärischer Bodeneinheiten kosten $NUMBER8 % weniger."}},
    {0xc827d1383f09e3bdull, 0x05ccacbe52eb05cfull, 0x0cb9e255e04265a1ull, 0xb34026db3e166c2cull,
     {L"Los navíos se crean un $NUMBER1% más rápido.",
      L"Los navíos se crean un $NUMBER1% más rápido. Barcos pesqueros gratuitos por cada nuevo muelle: $NUMBER8."},
     {L"Mejoras de unidades militares de tierra 25% más baratas.", L"Mejoras de unidades militares terrestres un $NUMBER8% más baratas."},
     {L"Mejoras de unidades militares 20% más baratas.", L"Mejoras de unidades militares terrestres un $NUMBER8% más baratas."}},
    {0x02f82aaccb0d64baull, 0x8c778bb400859ea9ull, 0xe3b9ba5ba824736aull, 0x5a820ec11e4c7204ull,
     {L"Les navires sont créés $NUMBER1% plus vite.",
      L"Les navires sont créés $NUMBER1% plus vite. Bateaux de pêche gratuits par nouveau port : $NUMBER8."},
     {L"25% sur le prix d'amélioration des unités militaires terrestres.",
      L"Les améliorations des unités militaires terrestres coûtent $NUMBER8 % de moins."},
     {L"20% sur le prix d'amélioration des unités militaires.",
      L"Les améliorations des unités militaires terrestres coûtent $NUMBER8 % de moins."}},
    {0xb0e4422d8a42da9aull, 0x5fd3c725f529c809ull, 0xce52e9dfd493144aull, 0xbab666c550947ffaull,
     {L"Velocità di creazione superiore del $NUMBER1% per le navi.",
      L"Velocità di creazione superiore del $NUMBER1% per le navi. Pescherecci gratuiti per ogni nuovo porto: $NUMBER8."},
     {L"Potenziamenti unità militari da terra 25% più economici.",
      L"Potenziamenti delle unità militari terrestri più economici del $NUMBER8%."},
     {L"Potenziamenti unità militari 20% più economici.",
      L"Potenziamenti delle unità militari terrestri più economici del $NUMBER8%."}},
};

} // namespace rf::tooltip_templates
