#ifndef RONMODBASE_XML_PATHS_H
#define RONMODBASE_XML_PATHS_H

#include <RoNFixes/hook_groups.h>
#include <stddef.h>

#define RONMODBASE_SUBSCRIBE_XML_PATH_V1_EXPORT "RoNModBaseSubscribeXmlPathV1"
#define RONMODBASE_CLAIM_XML_PATHS_V1_EXPORT "RoNModBaseClaimXmlPathsV1"
#define RONMODBASE_CLAIM_MAP_ASSETS_V1_EXPORT "RoNModBaseClaimMapAssetsV1"
#define RONMODBASE_CLAIM_MAP_ASSETS_V2_EXPORT "RoNModBaseClaimMapAssetsV2"
#define RONMODBASE_CLAIM_MAP_STYLE_LABEL_V1_EXPORT "RoNModBaseClaimMapStyleLabelV1"
#define RONMODBASE_CLAIM_CATEGORY_LABELS_V1_EXPORT "RoNModBaseClaimCategoryLabelsV1"

typedef struct RONModBaseXmlPathEventV1 {
    uint32_t size;
    const wchar_t* logical_path;
    uint32_t logical_length;
    const wchar_t* resolved_path;
    uint32_t resolved_length;
    const char* accepted_owner;
    const wchar_t* accepted_path;
} RONModBaseXmlPathEventV1;

/* Called before the engine's locale probe, on the thread performing the XML open.
   The event and its strings are borrowed for the callback. Return NULL to pass,
   or a nonempty terminated wide path of up to 32766 characters. The host copies
   the result before invoking another subscriber. Keep it valid until copied.
   Higher priority subscribers run first. Once a path is accepted, later
   subscribers receive its owner and path and their proposed paths are ignored.
   The engine still performs its usual locale probe and XML load.
   A provider is responsible for matching effective gameplay content and locale
   behavior across peers. Callbacks may run repeatedly and must avoid side effects
   on the game state. Callbacks and their code must remain valid until process exit. */
typedef const wchar_t* (__stdcall *RONModBaseResolveXmlPathV1Fn)(const RONModBaseXmlPathEventV1* event);

/* Subscribe once during prepare. Uses RONModBaseHookGroupResult. */
typedef uint32_t (__stdcall *RONModBaseSubscribeXmlPathV1Fn)(RONModBaseResolveXmlPathV1Fn resolve);

typedef struct RONModBaseXmlPathClaimV1 {
    const wchar_t* logical_path;
    const wchar_t* source_path;
    const char* expected_sha256; /* Optional lowercase hex digest of the exact source file. */
} RONModBaseXmlPathClaimV1;

typedef struct RONModBaseXmlPathConflictV1 {
    uint32_t candidate_index;
    char owner[64];
} RONModBaseXmlPathConflictV1;

/* During prepare, reserve 1 to 64 exact logical XML names as a unit. The
   host compares ASCII case and slash direction, retaining the leading .\ when
   supplied. Each source is an absolute .xml file. The engine loads that exact
   file for a claim, including when a language-suffixed sibling exists.
   The host keeps the files open read-only and records their SHA-256 values and
   logical names in the provider's required multiplayer contribution.
   The first accepted claim for each logical name wins in plugin priority order.
   Any collision refuses the entire new claim and reports the earlier owner.
   A native hook overlap also returns CONFLICT, with owner available in the
   host log and no claim conflict output.
   During resolution a reserved path is already accepted when dynamic
   subscribers run. All input buffers are borrowed for this call only. */
typedef uint32_t (__stdcall *RONModBaseClaimXmlPathsV1Fn)(const RONModBaseXmlPathClaimV1* paths,
    uint32_t count, RONModBaseXmlPathConflictV1* conflict);

/* Like the XML claim, but also accepts exact .tga assets under terrain art/tilesets.
   XML and texture paths, pinned inputs and the hook spans are admitted together.
   A TGA source is an absolute .tga file. Its logical path pairs the native
   tileset BASEDIR with the exact requested name. The leading ./ is optional for
   textures. Unclaimed resources keep the native resolution and error behavior. */
typedef uint32_t (__stdcall *RONModBaseClaimMapAssetsV1Fn)(const RONModBaseXmlPathClaimV1* paths,
    uint32_t count, RONModBaseXmlPathConflictV1* conflict);

/* Like V1, with explicit consent to reuse an earlier pinned path with the
   exact same contents, even from a different source directory. Use this only
   when the asset's interpretation is independent of its source directory.
   If expected_sha256 is supplied it must match the pinned digest. Otherwise
   the host verifies the candidate file against that digest. The earlier owner
   keeps its path and multiplayer contribution. Any unfulfilled claim still
   refuses the new group as a whole. */
typedef uint32_t (__stdcall *RONModBaseClaimMapAssetsV2Fn)(const RONModBaseXmlPathClaimV1* paths,
    uint32_t count, RONModBaseXmlPathConflictV1* conflict);

typedef struct RONModBaseMapStyleLabelConflictV1 {
    char owner[64]; /* Earlier claimant for the same map style ID, if any. */
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseMapStyleLabelConflictV1;

/* During prepare, reserve a local display label for an existing map style ID
   (0..22 in EE June 2024). The native row must also have expected_key.
   Both strings are copied and may contain 1..96 UTF-16 code units. Labels can
   include native icon markup. The local menu uses the first accepted label in
   plugin priority order. Configuration lookup, rule values, and selection IDs
   still use native data. The label is excluded from multiplayer fingerprints.
   A provider can request it after its associated map assets have been accepted. */
typedef uint32_t (__stdcall *RONModBaseClaimMapStyleLabelV1Fn)(uint32_t map_style_id,
    const wchar_t* expected_key, const wchar_t* label, RONModBaseMapStyleLabelConflictV1* conflict);

enum RONModBaseCategoryLabelTableV1 {
    RONMODBASE_CATEGORY_LABEL_MAP_STYLES = 1,
    RONMODBASE_CATEGORY_LABEL_POPULATION = 2,
};

enum RONModBaseCategoryLabelMatchV1 {
    RONMODBASE_CATEGORY_LABEL_MATCH_DATA = 1,
};

typedef struct RONModBaseCategoryLabelV1 {
    uint32_t table;
    uint32_t row;
    const wchar_t* expected_key;
    const wchar_t* label;
    uint32_t match;
    int32_t expected_data;
} RONModBaseCategoryLabelV1;

typedef struct RONModBaseCategoryLabelConflictV1 {
    uint32_t candidate_index;
    char owner[64];
    RONModBaseHookConflictV1 hook_conflict;
} RONModBaseCategoryLabelConflictV1;

/* During prepare, claim up to 29 existing combo-box labels as one group.
   Match the native row by expected_key, RONMODBASE_CATEGORY_LABEL_MATCH_DATA,
   or both. Valid rows are 0..22 for map styles and 0..5 for population.
   The host copies strings of up to 96 UTF-16 code units. A collision refuses
   the whole claim. The first claimant keeps each table and row in priority order.
   Only the local displayed caption changes. When the population summary site is
   available, the loading screen and Objectives reuse the accepted caption.
   Configuration keys, row values, selection indices, and multiplayer
   fingerprints retain their native behavior. */
typedef uint32_t (__stdcall *RONModBaseClaimCategoryLabelsV1Fn)(const RONModBaseCategoryLabelV1* labels,
    uint32_t count, RONModBaseCategoryLabelConflictV1* conflict);

#endif
