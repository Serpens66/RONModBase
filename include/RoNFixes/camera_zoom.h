#ifndef RONFIXES_CAMERA_ZOOM_H
#define RONFIXES_CAMERA_ZOOM_H

#include "feature_status.h"

#define RONFIXES_REQUEST_CAMERA_ZOOM_V1_EXPORT "RoNFixesRequestCameraZoomV1"

/* Request the standard one-step extension from the installed camera service.
   The caller may rely on the extension only on RF_FEATURE_ACTIVE. V1 accepts
   extra_steps == 1. Before bootstrap the answer is RF_FEATURE_NOT_READY.
   A request respects the selected profile and never changes the game itself. */
typedef uint32_t (__stdcall *RoNFixesRequestCameraZoomV1Fn)(uint32_t extra_steps);

#endif
