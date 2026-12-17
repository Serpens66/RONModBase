#pragma once
#include <windows.h>
#include <cwchar>

namespace rf {
inline bool launcher_german() noexcept {
    // The starter, manager and live report must agree even across a managed restart.
    wchar_t language[3]{};
    if (GetEnvironmentVariableW(L"RONMODBASE_LANG", language, 3) == 2) {
        if (!_wcsicmp(language, L"en")) return false;
        if (!_wcsicmp(language, L"de")) return true;
    }
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_GERMAN;
}
}
