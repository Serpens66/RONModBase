#include <windows.h>
#include <RoNFixes/feature_status.h>

/* Call from a mod that already runs in the game process. */
BOOL RoNFixesExample_HasFartherZoom(HMODULE ronfixes)
{
    static const char feature_id[] = "farther_zoom";
    RoNFixesQueryFeatureV1Fn query;
    uint32_t status;

    if (!ronfixes)
        ronfixes = GetModuleHandleW(L"RoNFixes.dll");
    if (!ronfixes)
        return FALSE;

    query = (RoNFixesQueryFeatureV1Fn)GetProcAddress(ronfixes, RONFIXES_QUERY_FEATURE_V1_EXPORT);
    if (!query)
        return FALSE;

    status = query(feature_id, (uint32_t)(sizeof(feature_id) - 1));
    return status == RF_FEATURE_ACTIVE || status == RF_FEATURE_ACTIVE_VIA_BUNDLE;
}
