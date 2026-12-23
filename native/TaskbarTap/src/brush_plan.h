// Which brush each part of the taskbar gets. No XAML in here so it can be tested on its own.
#pragma once

#include "wf_taskbar.h"

#include <optional>
#include <string_view>

namespace wf
{
    enum class Part
    {
        Background,
        TopLine,
    };

    enum class BrushKind
    {
        Original, // leave Windows' own brush alone
        Solid,
        Acrylic,
    };

    struct BrushPlan
    {
        BrushKind kind = BrushKind::Original;
        uint32_t argb = 0;
        bool operator==(const BrushPlan&) const = default;
    };

    // Element names used by the Windows 11 taskbar.
    inline std::optional<Part> PartFromName(std::wstring_view) { return std::nullopt; }

    // `look` is empty while the original taskbar is wanted.
    inline BrushPlan PlanBrush(Part, const std::optional<WfTaskbarAppearance>&) { return {}; }
}
