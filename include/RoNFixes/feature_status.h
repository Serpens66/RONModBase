#ifndef RONFIXES_FEATURE_STATUS_H
#define RONFIXES_FEATURE_STATUS_H

#include <stdint.h>

#define RONFIXES_QUERY_FEATURE_V1_EXPORT "RoNFixesQueryFeatureV1"
#define RONFIXES_FEATURE_ID_MAX_BYTES 63u

/* NATIVE_FEATURES data-package contract: strict parsing, combination carry,
   selected-content fingerprint and pre-world-replacement native save checks.
   Query ACTIVE after startup only when the installed package guard is admitted. */
#define RONMODBASE_NATIVE_DATA_REQUIREMENTS_V1 1u
#define RONMODBASE_NATIVE_DATA_REQUIREMENTS_V1_FEATURE "data_native_requirements_v1"

enum RoNFixesFeatureStatus {
    RF_FEATURE_ACTIVE = 1,
    RF_FEATURE_ACTIVE_VIA_BUNDLE = 2,
    RF_FEATURE_OFF = 3,
    RF_FEATURE_UNAVAILABLE = 4,
    RF_FEATURE_UNKNOWN = 5,
    RF_FEATURE_NOT_READY = 6,
    RF_FEATURE_INVALID_ARGUMENT = 7
};

/* Resolve the export from the already loaded Win32 DLL. Pass the byte count
   without a terminator. The buffer must be readable for the supplied length.
   IDs use ASCII lowercase letters, digits and underscores. */
typedef uint32_t (__stdcall *RoNFixesQueryFeatureV1Fn)(const char* id, uint32_t length);

#endif
