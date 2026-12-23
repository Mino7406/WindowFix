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
        bool SetAll(const Look& look)
        {
            ForgetClosed();
            if (own_.empty() && Same(all_, look))
                return false;
            own_.clear();
            all_ = look;
            return true;
        }

        // For one taskbar, until the next SetAll.
        bool SetOne(HWND taskbar, const WfTaskbarAppearance& look)
        {
            ForgetClosed();
            if (Same(For(taskbar), look))
                return false;
            if (Same(all_, look))
                own_.erase(taskbar);
            else if (SetPropW(taskbar, kMark, reinterpret_cast<HANDLE>(1)))
                own_[taskbar] = look;
            return true;
        }

        // `taskbar` may be null when it is not known: that one follows the others.
        Look For(HWND taskbar) const
        {
            const auto found = own_.find(taskbar);
            return found == own_.end() || !IsMarked(taskbar) ? all_ : Look(found->second);
        }

    private:
        // Windows gives the handle of a closed window to a new one some day. The mark goes away with the window it was put
        // on, so a new taskbar never gets the look of an old one. It is not taken off otherwise: a refresh may be under way
        // with a copy of these looks, and a mark without an entry means nothing.
        static constexpr wchar_t kMark[] = L"WindowFixTaskbar.Look";
        static bool IsMarked(HWND window) { return GetPropW(window, kMark) != nullptr; }

        void ForgetClosed()
        {
            std::erase_if(own_, [](const auto& entry) { return !IsMarked(entry.first); });
        }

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
