// Asks the XAML runtime of another process to load this DLL, through the documented XAML Diagnostics entry point.
#pragma once

#include <windows.h>

namespace wf
{
    // {5B0B8E0E-6C2B-4F0B-9C53-2C7C6E5C8E11}
    inline constexpr CLSID kTapClsid = {0x5b0b8e0e, 0x6c2b, 0x4f0b, {0x9c, 0x53, 0x2c, 0x7c, 0x6e, 0x5c, 0x8e, 0x11}};

    // Returns at once; the work happens on a thread of its own because the XAML runtime offers no timeout.
    // False when an earlier attempt for the same process still runs, or the thread could not be started.
    bool LoadTapInto(DWORD pid, ULONGLONG deadline);
}
