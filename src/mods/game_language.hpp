#pragma once
#include "core/module.hpp"
#include <RoNFixes/game_language.h>
#include <string_view>

namespace rf::game_language {

std::vector<HookRequest> hooks(bool patch_workshop_help);
const char* active() noexcept;

inline std::string_view active_or_english() noexcept {
    const auto host = GetModuleHandleW(L"RONModBase.dll");
    const auto get_language = host ? reinterpret_cast<RoNModBaseGetGameLanguageV1Fn>(
        GetProcAddress(host, RONMODBASE_GET_GAME_LANGUAGE_V1_EXPORT)) : nullptr;
    const auto language = get_language ? get_language() : nullptr;
    return language ? language : "en";
}

}
