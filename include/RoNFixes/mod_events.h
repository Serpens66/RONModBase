#ifndef RONFIXES_MOD_EVENTS_H
#define RONFIXES_MOD_EVENTS_H

#include <stdint.h>

#define RONFIXES_READ_MOD_EVENT_V1_EXPORT "RoNFixesReadModEventV1"

enum RoNFixesModEventKind {
    RF_MOD_CONTEXT_ENTERED = 1,
    RF_MOD_CONTEXT_LEFT = 2,
    RF_MOD_FILE_OBSERVED = 3,
    RF_MOD_SAVE_WRITER_FINISHED = 4,
    RF_MOD_SAVE_READER_FINISHED = 5,
    RF_MOD_REPLAY_PROMOTED = 6,
    RF_MOD_REPLAY_HEADER_ACCEPTED = 7
};

enum RoNFixesModFileSource {
    RF_MOD_SOURCE_NONE = 0,
    RF_MOD_XML_PARSED = 1,
    RF_MOD_BHS_READ = 2,
    RF_MOD_TGA_DECODED = 3,
    RF_MOD_SCENARIO_READ = 4,
    /* The game parsed a generated rules.xml. The file field names its source fragment. */
    RF_MOD_ADDITIVE_RULES_PARSED = 5
};

enum RoNFixesModOrigin {
    RF_MOD_ORIGIN_NONE = 0,
    RF_MOD_ORIGIN_LOCAL = 1,
    RF_MOD_ORIGIN_WORKSHOP = 2
};

enum RoNFixesModEventResult {
    RF_MOD_EVENT_OK = 0,
    RF_MOD_EVENT_EMPTY = 1,
    RF_MOD_EVENT_GAP = 2,
    RF_MOD_EVENT_UNAVAILABLE = 3,
    RF_MOD_EVENT_INVALID_ARGUMENT = 4
};

/* Context and package fields are UTF-8. Mod paths are package-relative and
   slash-separated. Workshop package identifiers are decimal item folder names.
   Save and replay events carry a game-relative path or a basename outside
   the game tree. These observations do not authenticate the artifact. */
typedef struct RoNFixesModEventV1 {
    uint64_t sequence;
    uint64_t context_instance;
    uint32_t kind;
    uint32_t origin;
    uint32_t source;
    uint32_t reserved;
    char context[64];
    char package[768];
    char file[4096];
} RoNFixesModEventV1;

/* Start with after_sequence=0, then pass the returned sequence. GAP returns a
   usable event and means older events were discarded. Pass sizeof(*event).
   All other nonzero results leave the output alone. The export can be polled
   from the game process after bootstrap. */
typedef uint32_t (__stdcall *RoNFixesReadModEventV1Fn)(
    uint64_t after_sequence, RoNFixesModEventV1* event, uint32_t size);

#endif
