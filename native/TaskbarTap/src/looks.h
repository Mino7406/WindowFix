// Which look each taskbar should have. No XAML in here so it can be tested on its own.
#pragma once

#include "wf_taskbar.h"

#include <optional>

namespace wf
{
    class Looks
    {
    public:
        using Look = std::optional<WfTaskbarAppearance>; // empty: the original taskbar

        bool SetAll(const Look&) { return false; }
        bool SetOne(HWND, const WfTaskbarAppearance&) { return false; }
        Look For(HWND) const { return std::nullopt; }
    };
}
