#ifndef RONMODBASE_PATH_TREE_CACHE_H
#define RONMODBASE_PATH_TREE_CACHE_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_REQUEST_PATH_TREE_CACHE_V1_EXPORT "RoNModBaseRequestPathTreeCacheV1"
#define RONMODBASE_READ_PATH_TREE_CACHE_STATS_V1_EXPORT "RoNModBaseReadPathTreeCacheStatsV1"

/* Request during prepare. The verified native search, insert and lifetime hooks
   are reserved as a group. Identical requests share one cache. The optional
   result identifies the earlier owner on CONFLICT. Accepted requests enter
   the multiplayer agreement until cross-client equivalence is verified. */
typedef uint32_t (__stdcall *RONModBaseRequestPathTreeCacheV1Fn)(RONModBaseHookConflictV1* conflict);

typedef struct RONModBasePathTreeCacheStatsV1 {
    uint32_t size;
    uint64_t indexed_hits;
    uint64_t indexed_misses;
    uint64_t native_lookups;
    uint32_t indexed_trees;
    uint32_t evictions;
    uint64_t storage_bytes;
} RONModBasePathTreeCacheStatsV1;

/* A copied diagnostic snapshot. Initialize size to sizeof the V1 struct.
   Returns one on success, zero before activation or on invalid input. */
typedef uint32_t (__stdcall *RONModBaseReadPathTreeCacheStatsV1Fn)(RONModBasePathTreeCacheStatsV1* stats);

#endif
