#ifndef RONMODBASE_WORLD_COORDINATES_H
#define RONMODBASE_WORLD_COORDINATES_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_REQUEST_WORLD_COORDINATE_CAPACITY_V1_EXPORT "RoNModBaseRequestWorldCoordinateCapacityV1"
#define RONMODBASE_READ_WORLD_COORDINATE_CAPACITY_V1_EXPORT "RoNModBaseReadWorldCoordinateCapacityV1"

/* Maximum extent of a signed coordinate shifted by four, the broadest native reader. */
#define RONMODBASE_WORLD_COORDINATE_CAPACITY_MAX (1u << 27)

/* During prepare, request a minimum number of entries on each side of zero
   in the native coordinate table. RONModBase shares one rules loader hook and
   combines accepted minima by taking the highest. The loaded rules can still
   require a larger table. The requested floor is multiplayer-relevant.
   Earlier overlapping native claims are reported on CONFLICT. */
typedef uint32_t (__stdcall *RONModBaseRequestWorldCoordinateCapacityV1Fn)(uint32_t minimum_entries_per_side,
    RONModBaseHookConflictV1* conflict);

/* On the game thread, read the current number of entries on each side. The
   valid native indices are [-capacity, capacity - 1]. Zero means there is no
   live table. Before rules load this can report the original menu capacity. */
typedef uint32_t (__stdcall *RONModBaseReadWorldCoordinateCapacityV1Fn)(void);

#endif
