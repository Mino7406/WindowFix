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
        Blur,
    };

    struct BrushPlan
    {
        BrushKind kind = BrushKind::Original;
        uint32_t argb = 0;
        bool operator==(const BrushPlan&) const = default;
    };

    // Element names used by the Windows 11 taskbar.
    constexpr std::optional<Part> PartFromName(std::wstring_view name)
    {
        if (name == L"BackgroundFill")
            return Part::Background;
        if (name == L"BackgroundStroke")
            return Part::TopLine;
        return std::nullopt;
    }

    // `look` is empty while the original taskbar is wanted.
    constexpr BrushPlan PlanBrush(Part part, const std::optional<WfTaskbarAppearance>& look)
    {
        if (!look)
            return {};
        if (part == Part::TopLine)
            return look->hideTopLine ? BrushPlan{BrushKind::Solid, 0} : BrushPlan{};
        return {look->style == WfTaskbarStyle_Glass ? BrushKind::Acrylic : BrushKind::Solid, look->tintArgb};
    }
}
