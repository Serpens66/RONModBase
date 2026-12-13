#ifndef RONFIXES_CAMERA_ZOOM_H
#define RONFIXES_CAMERA_ZOOM_H

#include "feature_status.h"

#define RONFIXES_REQUEST_CAMERA_ZOOM_V1_EXPORT "RoNFixesRequestCameraZoomV1"
#define RONMODBASE_REQUEST_CAMERA_ZOOM_OUT_LIMIT_V1_EXPORT "RoNModBaseRequestCameraZoomOutLimitV1"
#define RONMODBASE_QUERY_CAMERA_ZOOM_OUT_LIMIT_V1_EXPORT "RoNModBaseQueryCameraZoomOutLimitV1"

enum RONModBaseCameraZoomResult {
    RONMODBASE_CAMERA_ZOOM_OK = 0,
    RONMODBASE_CAMERA_ZOOM_OFF = 1,
    RONMODBASE_CAMERA_ZOOM_NOT_READY = 2,
    RONMODBASE_CAMERA_ZOOM_INVALID_ARGUMENT = 3,
    RONMODBASE_CAMERA_ZOOM_CONFLICT = 4,
    RONMODBASE_CAMERA_ZOOM_REFUSED = 5
};

/* Request the standard one-step extension from the installed camera service.
   The caller may rely on the extension only on RF_FEATURE_ACTIVE. V1 accepts
   extra_steps == 1. Before bootstrap the answer is RF_FEATURE_NOT_READY.
   A request respects the selected profile and never changes the game itself. */
typedef uint32_t (__stdcall *RoNFixesRequestCameraZoomV1Fn)(uint32_t extra_steps);

/* Request the farthest native level allowed by the normal zoom-out command.
   Only levels 2 and 3 are supported. A native mode with an already wider
   limit retains that limit. The widest request wins across all plugins.
   Call synchronously in prepare on the host's bootstrap thread. OK accepts
   the request into the startup plan; game bytes have not changed yet.
   CONFLICT reports an earlier plan by a different owner. REFUSED reports
   a failed live-byte validation or other preparation error. Neither result
   changes the accepted plan. The consumer may skip this feature and continue.
   The policy is local presentation and immutable after startup. */
typedef uint32_t (__stdcall *RoNModBaseRequestCameraZoomOutLimitV1Fn)(uint32_t level);

/* After successful startup, OK writes the installed limit, and OFF means
   no shared policy was installed. Other results leave the output untouched. */
typedef uint32_t (__stdcall *RoNModBaseQueryCameraZoomOutLimitV1Fn)(uint32_t* level);

#endif
