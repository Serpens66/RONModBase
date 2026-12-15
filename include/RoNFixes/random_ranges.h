#ifndef RONMODBASE_RANDOM_RANGES_H
#define RONMODBASE_RANDOM_RANGES_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_REQUEST_INTEGER_RANDOM_MAPPING_V1_EXPORT "RoNModBaseRequestIntegerRandomMappingV1"
#define RONMODBASE_REQUEST_WEIGHTED_REGION_CHOICE_V1_EXPORT "RoNModBaseRequestWeightedRegionChoiceV1"
#define RONMODBASE_REQUEST_WIDE_REGION_CANDIDATES_V1_EXPORT "RoNModBaseRequestWideRegionCandidatesV1"

enum RONModBaseIntegerRandomMapping {
    RONMODBASE_INTEGER_RANDOM_MIXED_MULTIPLY_HIGH = 1,
    RONMODBASE_INTEGER_RANDOM_CBP_ALPHA11 = 2
};

/* Call during prepare on the bootstrap thread. Equal requests share a patch
   group. An overlapping claim returns CONFLICT and identifies the earlier
   owner when conflict is provided. OK adds the effective mapping to the
   multiplayer agreement.

   MIXED_MULTIPLY_HIGH applies globally to the engine's integer range method.
   The signed bounds are ordered and the upper bound is exclusive unless
   both are equal. Equal bounds return without advancing the generator.
   After the native update, the mapping multiplies the range width by
   seed ^ (seed >> 16) and adds the upper 32 bits of the unsigned 64-bit product
   to the lower bound. Floating-point draws keep their native behavior.

   CBP_ALPHA11 keeps the native integer range diagnostic and uses the
   upper 16 bits of the advanced seed. The 32-bit product is shifted
   right by 16 and added to the lower bound. The integer draw, the
   floating-point overload and BHS rand_real all use the same
   update: seed * 69069 + 1 modulo 2^32. The floating-point mapping
   stays native. Different modes cannot share this service. */
typedef uint32_t (__stdcall *RONModBaseRequestIntegerRandomMappingV1Fn)(uint32_t mapping,
    RONModBaseHookConflictV1* conflict);

/* Call during prepare after MIXED_MULTIPLY_HIGH has been accepted. The host
   widens both regional resource and terrain-group searches as one request.
   Their initial native draw has an exclusive upper bound of INT32_MAX. Each
   search then walks a complete one-based local cycle sized to its region.
   The native acceptance and placement logic remains in charge. The host adds
   the policy to the requesting plugin's required multiplayer agreement. */
typedef uint32_t (__stdcall *RONModBaseRequestWideRegionCandidatesV1Fn)(RONModBaseHookConflictV1* conflict);

/* Choose both regional list start cursors by populated region size. Requires
   the effective Mixed RNG mapping. Equivalent requests share both sites.
   A conflict reports the previous owner. Multiplayer-required. */
typedef uint32_t (__stdcall *RONModBaseRequestWeightedRegionChoiceV1Fn)(RONModBaseHookConflictV1* conflict);

#endif
