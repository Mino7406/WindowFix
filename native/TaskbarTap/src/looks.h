// Which look each taskbar should have. No XAML in here so it can be tested on its own.
#pragma once

#include "wf_taskbar.h"

#include <map>
#include <optional>

namespace wf
{
    // The setters tell whether anything changed: the same look may be asked for again and again.
    class Looks
    {
    public:
        using Look = std::optional<WfTaskbarAppearance>; // empty: the original taskbar

        // For every taskbar, including those that show up later. Ends the looks of single taskbars.
        bool SetAll(Look look)
        {
            if (own_.empty() && Same(all_, look))
                return false;
            own_.clear();
            all_ = look;
            return true;
        }

        // For one taskbar, until the next SetAll.
        bool SetOne(HWND taskbar, const WfTaskbarAppearance& look)
        {
            std::erase_if(own_, [](const auto& entry) { return !IsWindow(entry.first); });
            if (Same(For(taskbar), look))
                return false;
            if (Same(all_, look))
                own_.erase(taskbar);
            else
                own_[taskbar] = look;
            return true;
        }

        // `taskbar` may be null when it is not known: that one follows the others.
        Look For(HWND taskbar) const
        {
            const auto found = own_.find(taskbar);
            return found == own_.end() ? all_ : Look(found->second);
        }

    private:
        static bool Same(const Look& a, const Look& b)
        {
            if (!a || !b)
                return a.has_value() == b.has_value();
            return a->style == b->style && a->hideTopLine == b->hideTopLine
                && (a->tintArgb == b->tintArgb || a->style == WfTaskbarStyle_Normal);
        }

        Look all_;
        std::map<HWND, WfTaskbarAppearance> own_;
    };
}
