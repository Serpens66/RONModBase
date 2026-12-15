#ifndef RONMODBASE_CITY_CAPTURE_H
#define RONMODBASE_CITY_CAPTURE_H

#include <RoNFixes/hook_groups.h>

#define RONMODBASE_SUBSCRIBE_CITY_CAPTURE_V1_EXPORT "RoNModBaseSubscribeCityCaptureV1"
#define RONMODBASE_SUBSCRIBE_CITY_CAPTURE_REFUSAL_V1_EXPORT "RoNModBaseSubscribeCityCaptureRefusalV1"
#define RONMODBASE_REQUEST_CITY_CAPTURE_SPELL_NAMES_V1_EXPORT "RoNModBaseRequestCityCaptureSpellNamesV1"
#define RONMODBASE_QUERY_BUILDING_ROOM_V1_EXPORT "RoNModBaseQueryBuildingRoomV1"

enum RONModBaseCityCaptureSource {
    RONMODBASE_CITY_CAPTURE_UNKNOWN = 0,
    RONMODBASE_CITY_CAPTURE_COMBAT = 1,
    RONMODBASE_CITY_CAPTURE_ASSIMILATE = 2,
    RONMODBASE_CITY_CAPTURE_BRIBE = 3,
    RONMODBASE_CITY_CAPTURE_DEFEAT = 4,
    RONMODBASE_CITY_CAPTURE_SWITCH_TEAMS = 5,
    RONMODBASE_CITY_CAPTURE_SWITCH_TYPE = 6
};

typedef struct RONModBaseCityV1 {
    int32_t player;
    int32_t city_index; /* Player's city list. */
    int32_t center_slot; /* Player's object list. */
    int32_t coord_x; /* Decoded native Coord, rather than a tile index. */
    int32_t coord_y;
} RONModBaseCityV1;

typedef struct RONModBaseCityCaptureRequestV1 {
    uint32_t size;
    uint32_t source;
    RONModBaseCityV1 previous;
    int32_t receiving_player;
} RONModBaseCityCaptureRequestV1;

typedef struct RONModBaseCityCaptureEventV1 {
    uint32_t size;
    uint32_t source;
    RONModBaseCityV1 previous;
    RONModBaseCityV1 current;
} RONModBaseCityCaptureEventV1;

enum RONModBaseCityCaptureDecision {
    RONMODBASE_CITY_CAPTURE_ALLOW = 0,
    RONMODBASE_CITY_CAPTURE_DENY = 1
};

typedef uint32_t (__stdcall *RONModBaseCheckCityCaptureV1Fn)(const RONModBaseCityCaptureRequestV1*);
typedef void (__stdcall *RONModBaseOnCityCapturedV1Fn)(const RONModBaseCityCaptureEventV1*);

typedef struct RONModBaseCityCaptureSubscriberV1 {
    uint32_t size;
    RONModBaseCheckCityCaptureV1Fn check;
    RONModBaseOnCityCapturedV1Fn captured;
} RONModBaseCityCaptureSubscriberV1;

/* Subscribe once during prepare with at least one callback. The host copies
   the descriptor. Calls run synchronously on the engine thread performing the transfer. Snapshot
   pointers are valid only during the callback. Keep callback code valid
   through process exit and do not initiate a game action inside a callback.
   The first DENY in plugin priority order prevents the concrete transfer.
   Unknown callers are observational only. A successful transfer fires captured
   after the new owner has an active city entry. A check automatically makes
   the provider network-required. Return values use RONModBaseHookGroupResult. */
typedef uint32_t (__stdcall *RONModBaseSubscribeCityCaptureV1Fn)(const RONModBaseCityCaptureSubscriberV1*);

typedef struct RONModBaseCityCaptureRefusalV1 {
    uint32_t size;
    RONModBaseCityCaptureRequestV1 request;
    const char* owner; /* Plugin ID of the policy that blocked the capture. */
    uint32_t local_receiver;
} RONModBaseCityCaptureRefusalV1;

/* Observes the selected veto, including spell preflight. Native failures and
   unknown callers do not produce this event. It shares the existing adapter
   and can be registered before any policy. Callbacks run in plugin priority
   order on the engine thread. Event, owner and buffer are borrowed. For a
   local receiver, optionally place a short NUL-terminated message in the
   supplied buffer. The host displays the first valid message. A passive
   observer has no multiplayer footprint and may run with local settings. */
typedef void (__stdcall *RONModBaseOnCityCaptureRefusedV1Fn)(
    const RONModBaseCityCaptureRefusalV1* event, char* message, uint32_t capacity);
typedef uint32_t (__stdcall *RONModBaseSubscribeCityCaptureRefusalV1Fn)(
    RONModBaseOnCityCaptureRefusedV1Fn callback);

/* During prepare, request corrected local city names for Assimilate and
   Bribe. The host resolves the spell's target city before capture. The two
   name sites are reserved together and equal requests share the adapter.
   Optional conflict information applies to the whole request. Local only. */
typedef uint32_t (__stdcall *RONModBaseRequestCityCaptureSpellNamesV1Fn)(RONModBaseHookConflictV1* conflict);

enum RONModBaseBuildingRoom {
    RONMODBASE_BUILDING_ROOM_UNKNOWN = 0,
    RONMODBASE_BUILDING_ROOM_AVAILABLE = 1,
    RONMODBASE_BUILDING_ROOM_FULL = 2
};

/* Read-only check on the simulation thread for the verified live building layout.
   UNKNOWN includes changed layouts or inconsistent slots. AVAILABLE does not
   reserve a slot or guarantee later allocation success. */
typedef uint32_t (__stdcall *RONModBaseQueryBuildingRoomV1Fn)(int32_t player);

#define RONMODBASE_SUBSCRIBE_ASSIMILATION_UPGRADE_V1_EXPORT "RoNModBaseSubscribeAssimilationUpgradeV1"

typedef struct RONModBaseAssimilationUpgradeV1 {
    uint32_t size;
    int32_t original_type;  /* BuildData's original type. */
    int32_t target_type;    /* Engine's proposed upgrade. */
} RONModBaseAssimilationUpgradeV1;

/* During plugin preparation, register one policy for the stock Chinese
   assimilation upgrade. Runs synchronously on the engine thread only when
   stock has selected that upgrade. The event is borrowed. The first DENY in
   priority order skips the upgrade and leaves the rest of assimilation intact.
   ALLOW passes the stock request to later policies; it cannot force an upgrade.
   Policy providers are multiplayer-required. Return RONModBaseHookGroupResult. */
typedef uint32_t (__stdcall *RONModBaseCheckAssimilationUpgradeV1Fn)(
    const RONModBaseAssimilationUpgradeV1* event);
typedef uint32_t (__stdcall *RONModBaseSubscribeAssimilationUpgradeV1Fn)(
    RONModBaseCheckAssimilationUpgradeV1Fn callback, RONModBaseHookConflictV1* conflict);

#endif
