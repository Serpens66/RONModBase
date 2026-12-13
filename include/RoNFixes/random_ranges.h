#ifndef RONMODBASE_RANDOM_RANGES_H
#define RONMODBASE_RANDOM_RANGES_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_REQUEST_INTEGER_RANDOM_MAPPING_V1_EXPORT "RoNModBaseRequestIntegerRandomMappingV1"

enum RONModBaseIntegerRandomMapping {
    RONMODBASE_INTEGER_RANDOM_MIXED_MULTIPLY_HIGH = 1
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
   to the lower bound. Floating-point draws keep their native behavior. */
typedef uint32_t (__stdcall *RONModBaseRequestIntegerRandomMappingV1Fn)(uint32_t mapping,
    RONModBaseHookConflictV1* conflict);

#endif
