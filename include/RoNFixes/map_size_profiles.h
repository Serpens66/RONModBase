#ifndef RONMODBASE_MAP_SIZE_PROFILES_H
#define RONMODBASE_MAP_SIZE_PROFILES_H

#include <RoNFixes/hook_groups.h>
#include <RoNFixes/xml_paths.h>

#define RONMODBASE_CLAIM_MAP_SIZE_PROFILES_V1_EXPORT "RoNModBaseClaimMapSizeProfilesV1"
#define RONMODBASE_CLAIM_MAP_SIZE_PROFILES_WITH_XML_V1_EXPORT "RoNModBaseClaimMapSizeProfilesWithXmlV1"
#define RONMODBASE_CLAIM_MAP_SIZE_PROFILES_WITH_XML_V2_EXPORT "RoNModBaseClaimMapSizeProfilesWithXmlV2"
#define RONMODBASE_SET_MAP_SIZE_PROFILE_LABEL_V1_EXPORT "RoNModBaseSetMapSizeProfileLabelV1"

/* Concrete EE 2024 styles that the native random selector can return in any
   supported team configuration. Bit n represents native map style n. */
static inline uint32_t RONModBaseMapSizeRandomCandidatesV1(uint32_t style) {
    switch (style) {
        case 0: case 3: return UINT32_C(0x7cffc0);
        case 1: case 4: return UINT32_C(0x006fc0);
        case 2: case 5: return UINT32_C(0x7d9000);
        default: return 0;
    }
}

typedef struct RONModBaseMapSizeProfileV1 {
    uint32_t style;
    uint32_t slot;
    uint32_t raw_size;
    uint32_t style_16_cap;
} RONModBaseMapSizeProfileV1;

typedef struct RONModBaseMapSizeProfilesConflictV1 {
    uint32_t profile_index;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseMapSizeProfilesConflictV1;

/* During prepare, register explicit native style (0..22) and size slot (0..6)
   pairs for generated maps. Raw size is 6..495. Style 16 needs a cap in the
   same range; every other style must use zero as its cap. The engine's
   original scaling and half-world rules still apply. The selected style,
   including a random choice, must support the requested effective size.
   A random profile needs matching concrete profiles for every possible result
   in the same slot. Claim those profiles beforehand or in the same batch.

   Claim the world-coordinate capacity first, with more than 48 times the
   largest effective axis per side. Above 140 also request terrain picking.
   The host requires its gameplay observation and replay recorder. The
   provider must verify the generator, loaded assets and any remaining
   prerequisites for each proposed profile.

   Entries are copied and accepted together. The first different value per
   pair wins in plugin priority order and the conflict identifies its owner.
   Identical requests share the same profile. The profiles are part of the
   required simulation agreement. Live network starts also need a verified
   agreement for their current game. Existing menu slots and labels retain
   their native identity. */
typedef uint32_t (__stdcall *RONModBaseClaimMapSizeProfilesV1Fn)(const RONModBaseMapSizeProfileV1* profiles,
    uint32_t count, RONModBaseMapSizeProfilesConflictV1* conflict);

typedef struct RONModBaseMapSizeXmlConflictV1 {
    RONModBaseMapSizeProfilesConflictV1 profiles;
    RONModBaseXmlPathConflictV1 paths;
} RONModBaseMapSizeXmlConflictV1;

/* During prepare, accept the entire profile group and the exact XML routes
   it depends on together. File contents are pinned and fingerprinted under
   the same rules as RoNModBaseClaimXmlPathsV1. A failure leaves every new
   profile and route unclaimed. The conflict identifies the earlier profile,
   XML route or native hook owner when applicable. A route already pinned to
   the same normalized source path and explicitly requested SHA-256 can be
   reused. Its owner and the required XML contribution stay with the earlier
   provider. No route is opened again or reassigned. Counts must both be positive. */
typedef uint32_t (__stdcall *RONModBaseClaimMapSizeProfilesWithXmlV1Fn)(
    const RONModBaseMapSizeProfileV1* profiles, uint32_t profile_count,
    const RONModBaseXmlPathClaimV1* paths, uint32_t path_count, RONModBaseMapSizeXmlConflictV1* conflict);

/* Like V1, with explicit consent to reuse an earlier pinned XML route from a
   different source directory when the bytes match. Uses the same digest and
   ownership rules as RoNModBaseClaimMapAssetsV2 for XML inputs. The earlier
   provider retains the route and its required contribution. The caller must
   ensure the XML's meaning is independent of its own source path. */
typedef uint32_t (__stdcall *RONModBaseClaimMapSizeProfilesWithXmlV2Fn)(
    const RONModBaseMapSizeProfileV1* profiles, uint32_t profile_count,
    const RONModBaseXmlPathClaimV1* paths, uint32_t path_count, RONModBaseMapSizeXmlConflictV1* conflict);

/* During prepare, after claiming a size profile, its owner can copy a local
   single-line label (1..48 wide characters) for that profile at full size.
   The first label stays registered. The half-size case shows the calculated
   dimensions. A refused or unavailable label leaves the size profile active.
   The label does not affect the native category or simulation agreement. */
typedef uint32_t (__stdcall *RONModBaseSetMapSizeProfileLabelV1Fn)(
    uint32_t style, uint32_t slot, const wchar_t* label, RONModBaseMapSizeProfilesConflictV1* conflict);

#endif
