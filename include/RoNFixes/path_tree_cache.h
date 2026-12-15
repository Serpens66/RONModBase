#ifndef RONMODBASE_PATH_TREE_CACHE_H
#define RONMODBASE_PATH_TREE_CACHE_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_REQUEST_PATH_TREE_CACHE_V1_EXPORT "RoNModBaseRequestPathTreeCacheV1"
#define RONMODBASE_READ_PATH_TREE_CACHE_STATS_V1_EXPORT "RoNModBaseReadPathTreeCacheStatsV1"
#define RONMODBASE_READ_PATH_TREE_CACHE_STATS_V2_EXPORT "RoNModBaseReadPathTreeCacheStatsV2"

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

typedef struct RONModBasePathTreeCacheStatsV2 {
    uint32_t size;
    RONModBasePathTreeCacheStatsV1 base;
    uint64_t observed_inserts;
    uint64_t empty_lookups; /* Included in base.native_lookups. */
    uint64_t discarded_indexes;
    uint64_t memory_refusals; /* Table growth refused by the cap or allocator. */
    uint64_t table_bytes;     /* Live slot arrays alone. base.storage_bytes includes metadata. */
} RONModBasePathTreeCacheStatsV2;

/* Initialize size to sizeof the V2 struct. The result is one consistent
   process-local sample. Returns zero without modifying invalid or
   unavailable output. */
typedef uint32_t (__stdcall *RONModBaseReadPathTreeCacheStatsV2Fn)(RONModBasePathTreeCacheStatsV2* stats);

#endif
