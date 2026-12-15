#ifndef RONMODBASE_DIAGNOSTIC_LOG_H
#define RONMODBASE_DIAGNOSTIC_LOG_H

#include <stdint.h>

#define RONMODBASE_WRITE_DIAGNOSTIC_RECORD_V1_EXPORT "RoNModBaseWriteDiagnosticRecordV1"

/* Append one local MODDIAG record to the configured host log. Channel names
   contain 1-48 ASCII letters, digits, dots, underscores or hyphens. Payloads
   contain 1-1024 printable ASCII bytes. Lengths exclude terminators. Returns
   1 for an accepted record and 0 for invalid input or an internal failure.
   Log I/O failures follow the host's runtime log policy. Call infrequently. */
typedef uint32_t (__stdcall *RONModBaseWriteDiagnosticRecordV1Fn)(
    const char* channel, uint32_t channel_length, const char* payload, uint32_t payload_length);

#endif
