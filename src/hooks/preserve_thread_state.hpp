#pragma once

#include <windows.h>
#include <intrin.h>

namespace rf {
class PreserveThreadState {
    alignas(16) unsigned char floating_[512];
    const DWORD last_error_;
public:
    PreserveThreadState() noexcept : last_error_(GetLastError()) { _fxsave(floating_); }
    ~PreserveThreadState() noexcept { SetLastError(last_error_); _fxrstor(floating_); }
    PreserveThreadState(const PreserveThreadState&) = delete;
    PreserveThreadState& operator=(const PreserveThreadState&) = delete;
};
}
