using WindowFix.Core.Model;

namespace WindowFix.Core.Taskbar;

/// <summary>What is going on around one taskbar. Start, search and windows count only on the taskbar's own monitor.</summary>
public readonly record struct TaskbarSituation
{
    public bool BatterySaver { get; init; }
    public bool TaskView { get; init; }
    /// <summary>The user looks at the desktop through the windows; the desktop look wins over everything below it.</summary>
    public bool Peek { get; init; }
    public bool Start { get; init; }
    public bool Search { get; init; }
    public bool Maximized { get; init; }
    public bool Visible { get; init; }
}

/// <param name="Taskbar">Window of the taskbar (Shell_TrayWnd or Shell_SecondaryTrayWnd).</param>
public readonly record struct TaskbarReading(nint Taskbar, TaskbarSituation Situation);

/// <summary>
/// Kinds of events worth listening to. <see cref="Maximized"/> comes on top of <see cref="Windows"/>: it is the only one
/// that costs anything while the mouse moves.
/// </summary>
[Flags]
public enum TaskbarWatch { None = 0, Windows = 1, Start = 2, Search = 4, TaskView = 8, BatterySaver = 16, Maximized = 32 }

/// <summary>Tells what is going on around each taskbar, woken by Windows' own events only.</summary>
public interface ITaskbarSensor : IDisposable
{
    /// <summary>
    /// Raised on a background thread with all taskbars: once after <see cref="Watch"/> asked for something new, then
    /// whenever something changed.
    /// </summary>
    event Action<IReadOnlyList<TaskbarReading>>? Changed;

    /// <summary>
    /// Listens to exactly these things from now on; <see cref="TaskbarWatch.None"/> stops everything. Returns at once and
    /// does nothing when it is asked for the same again.
    /// </summary>
    /// <param name="taskbar">Main taskbar. A new one means Explorer restarted.</param>
    void Watch(TaskbarWatch what, nint taskbar);

    /// <summary>
    /// The next reading is reported even if nothing changed. It still waits for the next event; this alone wakes nothing.
    /// </summary>
    void RepeatNextReading();
}

public static class TaskbarStateResolver
{
    /// <summary>Which look counts when several situations are true at once (design 8). Switched-off ones are skipped.</summary>
    public static TaskbarState Resolve(TaskbarLooks looks, TaskbarSituation s)
    {
        if (s.BatterySaver && looks.BatterySaver.Enabled) return TaskbarState.BatterySaver;
        if (s.TaskView && looks.TaskViewOpened.Enabled) return TaskbarState.TaskViewOpened;
        if (s.Peek) return TaskbarState.Desktop;
        if (s.Start && looks.StartOpened.Enabled) return TaskbarState.StartOpened;
        if (s.Search && looks.SearchOpened.Enabled) return TaskbarState.SearchOpened;
        if (s.Maximized && looks.MaximizedWindow.Enabled) return TaskbarState.MaximizedWindow;
        if (s.Visible && looks.VisibleWindow.Enabled) return TaskbarState.VisibleWindow;
        return TaskbarState.Desktop;
    }

    public static TaskbarWatch Needs(TaskbarLooks looks) =>
        (looks.VisibleWindow.Enabled || looks.MaximizedWindow.Enabled ? TaskbarWatch.Windows : 0)
        | (looks.MaximizedWindow.Enabled ? TaskbarWatch.Maximized : 0)
        | (looks.StartOpened.Enabled ? TaskbarWatch.Start : 0)
        | (looks.SearchOpened.Enabled ? TaskbarWatch.Search : 0)
        | (looks.TaskViewOpened.Enabled ? TaskbarWatch.TaskView : 0)
        | (looks.BatterySaver.Enabled ? TaskbarWatch.BatterySaver : 0);
}

/// <summary>What Windows knows about a top-level window, read without asking the window itself (a hung app never answers).</summary>
internal readonly record struct WindowFacts(bool Visible, bool Minimized, bool Maximized, bool Cloaked, bool Empty,
    bool OfExplorer, long Style, long ExStyle, nint Monitor, string ClassName)
{
    /// <summary>File name of the process, filled in only for <see cref="ShellSurfaceClass"/>.</summary>
    public string Exe { get; init; } = "";

    public bool CoversMonitor { get; init; }

    /// <summary>It appeared while the user held Alt: the window list of Alt+Tab, which looks just like the task view.</summary>
    public bool AltTab { get; init; }

    public const string ShellSurfaceClass = "Windows.UI.Core.CoreWindow";
    public const string ExplorerSurfaceClass = "XamlExplorerHostIslandWindow";

    private const long WS_CAPTION = 0x00C00000, WS_MAXIMIZEBOX = 0x00010000;
    private const long WS_EX_TRANSPARENT = 0x20, WS_EX_TOOLWINDOW = 0x80, WS_EX_APPWINDOW = 0x40000, WS_EX_NOACTIVATE = 0x08000000;

    /// <summary>
    /// Whether the user would call this an open window. Not: anything hidden, minimized, on another virtual desktop
    /// (cloaked) or outside every monitor; tool windows such as WindowFix's own pin tab; popups that never get the focus;
    /// click-through overlays; and Windows' own surfaces: toasts, start and search are bare CoreWindows (a store app sits in
    /// an ApplicationFrameWindow), and what Explorer shows without a caption is the desktop, a taskbar or a flyout.
    /// </summary>
    public bool IsOpenWindow =>
        Visible && !Minimized && !Cloaked && !Empty && Monitor != 0
        && (ExStyle & (WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT)) == 0
        && ((ExStyle & WS_EX_NOACTIVATE) == 0 || (ExStyle & WS_EX_APPWINDOW) != 0)
        && (!OfExplorer || (Style & WS_CAPTION) == WS_CAPTION)
        && ClassName != ShellSurfaceClass;

    /// <summary>Whether it can become maximized or stop being it. Most games can't, so nobody has to follow them.</summary>
    public bool CanTurnMaximized => IsOpenWindow && (Maximized || (Style & WS_MAXIMIZEBOX) != 0);

    /// <summary>Stays "false" on a Windows version that names these processes differently: then the situation just never applies.</summary>
    public bool IsOpenStart => IsOpenSurfaceOf("StartMenuExperienceHost.exe");
    public bool IsOpenSearch => IsOpenSurfaceOf("SearchHost.exe");

    /// <summary>
    /// Explorer shows the task view (Win+Tab) in a window over the whole monitor. The bar with snap layouts, which appears
    /// while a window is dragged, has the same class but is a click-through strip at the top. The title would name each of
    /// them, but it is translated.
    /// </summary>
    public bool IsOpenTaskView =>
        Visible && !Cloaked && OfExplorer && ClassName == ExplorerSurfaceClass && CoversMonitor && !AltTab
        && (ExStyle & WS_EX_TRANSPARENT) == 0;

    private bool IsOpenSurfaceOf(string exe) =>
        Visible && !Cloaked && ClassName == ShellSurfaceClass && Exe.Equals(exe, StringComparison.OrdinalIgnoreCase);
}

internal static class TaskbarSituationRules
{
    /// <summary>Windows, start and search count for the taskbar on the same monitor, the rest for all of them.</summary>
    public static TaskbarReading[] Combine(IReadOnlyList<(nint Window, nint Monitor)> taskbars, IReadOnlyList<WindowFacts> windows, bool batterySaver)
    {
        var readings = new TaskbarReading[taskbars.Count];
        bool taskView = windows.Any(w => w.IsOpenTaskView);
        for (int i = 0; i < readings.Length; i++)
        {
            var here = windows.Where(w => w.Monitor == taskbars[i].Monitor).ToList();
            readings[i] = new(taskbars[i].Window, new TaskbarSituation
            {
                BatterySaver = batterySaver,
                TaskView = taskView,
                Start = here.Any(w => w.IsOpenStart),
                Search = here.Any(w => w.IsOpenSearch),
                Maximized = here.Any(w => w.IsOpenWindow && w.Maximized),
                Visible = here.Any(w => w.IsOpenWindow),
            });
        }
        return readings;
    }
}

/// <summary>Lets a reading through when it differs from the one before, or once more on request (from any thread).</summary>
internal sealed class ReadingFilter
{
    private TaskbarReading[]? _last;
    private int _repeat;

    public void Repeat() => Interlocked.Exchange(ref _repeat, 1);

    public bool IsNews(TaskbarReading[] now)
    {
        bool repeat = Interlocked.Exchange(ref _repeat, 0) == 1;
        if (!repeat && _last is not null && now.AsSpan().SequenceEqual(_last)) return false;
        _last = now;
        return true;
    }
}

/// <summary>
/// Decides when to look again after an event: at once if nothing was read lately, never more often than every
/// <paramref name="gapMs"/>, and always once more <paramref name="settleMs"/> after the last event, because some events
/// come before the window has reached its new state. Without events it asks for nothing, so the thread sleeps. Times are milliseconds.
/// </summary>
internal sealed class ReadPacer(int gapMs, int settleMs)
{
    private long? _lastRead;
    private long? _due;
    private bool _settle;

    public void Event(long now)
    {
        _settle = true;
        long soonest = _lastRead is { } last ? Math.Max(now, last + gapMs) : now;
        _due = Math.Min(_due ?? soonest, soonest); // don't wait until the event before has settled
    }

    /// <summary>Milliseconds until the next look, or null = sleep until an event.</summary>
    public int? DueIn(long now) => _due is { } due ? (int)Math.Max(0, due - now) : null;

    public void Read(long now)
    {
        _lastRead = now;
        _due = _settle ? now + settleMs : null;
        _settle = false;
    }
}
