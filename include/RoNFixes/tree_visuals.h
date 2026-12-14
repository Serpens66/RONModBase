#ifndef RONMODBASE_TREE_VISUALS_H
#define RONMODBASE_TREE_VISUALS_H

#include <RoNFixes/hook_groups.h>
#include <stddef.h>

#define RONMODBASE_REGISTER_TREE_VARIANTS_V1_EXPORT "RoNModBaseRegisterTreeVariantsV1"

typedef struct RONModBaseTreeVariantV1 {
    uint32_t first_subtype;
    uint32_t subtype_count;
    const wchar_t* donor_name;
    uint32_t donor_length;
} RONModBaseTreeVariantV1;

/* During preparation register up to 32 non-overlapping fertile subtype ranges
   for an exact tileset name. The host copies the names and ranges. The first
   profile per tileset wins. Missing donor graphics use the map's own trees.
   This service is local to the renderer. */
typedef uint32_t (__stdcall *RONModBaseRegisterTreeVariantsV1Fn)(
    const wchar_t* tileset, uint32_t length, const RONModBaseTreeVariantV1* variants,
    uint32_t count, RONModBaseHookConflictV1* conflict);

#endif
