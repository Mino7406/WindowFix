using System.Runtime.InteropServices;
using System.Text;
using static WindowFix.Core.Platform.NativeMethods;

namespace WindowFix.Core.Taskbar;

/// <summary>
/// The real <see cref="ITaskbarSensor"/>: one background thread that sleeps until Windows reports an event, then reads the
/// state of all windows once. The thread exists only while something is watched. It never sends a message to another
/// app's window, so a hung app can't stop it, and it is not the UI thread, so it can't stop WindowFix either.
/// </summary>
/// <remarks>
/// Observed on Windows 11 build 22631, with own windows only:
/// - Maximizing or restoring the window that is already on top raises nothing but EVENT_OBJECT_LOCATIONCHANGE. That event
///   also comes with every mouse move, from the thread under the cursor. So it is asked for only while the maximized look
///   is switched on, only from threads whose window can turn maximized (<see cref="Session.Follow"/>), and collected in
///   batches (<see cref="Session.Sleep"/>). A game without a maximize button costs nothing.
/// - A window that a program moves to another monitor raises only the shell hook HSHELL_MONITORCHANGED.
/// - Everything else comes with rare events: show, hide, cloak, reorder of the desktop, minimize, end of dragging.
/// Peeking at the desktop has no documented event, so <see cref="TaskbarSituation.Peek"/> is never reported.
/// </remarks>
internal sealed class WindowsTaskbarSensor(Action<string>? log = null) : ITaskbarSensor
{
    private const int GapMs = 30;
    private const int SettleMs = 80;
    private const int BatchMs = 20;

    private readonly System.Threading.Lock _gate = new();
    private readonly AutoResetEvent _wake = new(false);
    private readonly ReadingFilter _filter = new();
    // Guarded by _gate.
    private (TaskbarWatch What, nint Taskbar) _asked;
    private int _changes; // of _asked: stopping and asking for the same again at once must still report again
    private bool _running;
    private bool _disposed;

    public event Action<IReadOnlyList<TaskbarReading>>? Changed;

    public void Watch(TaskbarWatch what, nint taskbar)
    {
        lock (_gate)
        {
            var asked = what == TaskbarWatch.None || _disposed ? default : (what, taskbar);
            if (asked == _asked) return;
            _asked = asked;
            _changes++;
            if (_running)
            {
                _wake.Set();
            }
            else if (asked != default)
            {
                _running = true;
                // It works for about 2 ms per look, but just when a program opens a window every core is often busy. With
                // normal priority it heard about that window up to 0.1 s later.
                new Thread(Run) { IsBackground = true, Priority = ThreadPriority.Highest, Name = "WindowFix taskbar sensor" }.Start();
            }
        }
    }

    public void RepeatNextReading() => _filter.Repeat();

    public void Dispose()
    {
        lock (_gate) _disposed = true;
        Watch(TaskbarWatch.None, 0);
    }

    private void Run()
    {
        Session? session = null;
        try
        {
            int seen = 0;
            var pacer = new ReadPacer(GapMs, SettleMs);
            while (true)
            {
                (TaskbarWatch What, nint Taskbar) asked;
                int changes;
                lock (_gate)
                {
                    asked = _asked;
                    changes = _changes;
                    if (asked == default)
                    {
                        _running = false; // from here on Watch starts a new thread
                        return;
                    }
                }
                if (changes != seen)
                {
                    session?.Dispose();
                    session = new Session(asked.What, asked.Taskbar);
                    seen = changes;
                    _filter.Repeat(); // report once even if nothing changed
                    pacer.Event(Environment.TickCount64);
                }

                session!.Sleep(_wake, pacer.DueIn(Environment.TickCount64));
                if (session.HandleEvents()) pacer.Event(Environment.TickCount64);

                if (pacer.DueIn(Environment.TickCount64) is 0)
                {
                    var now = session.Read();
                    pacer.Read(Environment.TickCount64);
                    if (_filter.IsNews(now)) Changed?.Invoke(now);
                }
            }
        }
        catch (Exception ex) // an extra: without it the taskbar just keeps the desktop look
        {
            try { log?.Invoke($"sensor stopped: {ex}"); } catch (Exception) { /* diagnostics only */ }
            lock (_gate)
            {
                _running = false;
                _asked = default;
            }
        }
        finally
        {
            session?.Dispose();
        }
    }

    /// <summary>One set of subscriptions. Everything belongs to the sensor thread: hooks end where they began.</summary>
    private sealed unsafe class Session : IDisposable
    {
        [ThreadStatic] private static Session? s_current; // the window procedure is static

        private readonly TaskbarWatch _what;
        private readonly uint _explorer;
        private readonly nint _desktop = GetDesktopWindow();
        private readonly WinEventProc _onEvent; // kept in a field so the GC never collects the callback
        private readonly List<nint> _hooks = [];
        private readonly HashSet<nint> _counted = []; // windows and taskbars that mattered in the last reading
        private readonly Dictionary<uint, string> _exeNames = [];
        private readonly uint _shellHook;
        private readonly nint _window;
        private readonly nint _powerNotification;
        private readonly Dictionary<uint, nint> _followed = []; // thread -> hook, see Follow
        private readonly HashSet<nint> _zoomed = []; // maximized windows in the last reading
        private Dictionary<nint, bool> _covers = []; // Explorer's surfaces over a whole monitor -> whether it is Alt+Tab
        private bool _dirty;

        public Session(TaskbarWatch what, nint taskbar)
        {
            _what = what;
            GetWindowThreadProcessId(taskbar, out _explorer);
            _onEvent = OnEvent;
            s_current = this;

            // Hidden, but a real top-level window: message-only ones don't get WM_DISPLAYCHANGE.
            _window = CreateWindowEx((uint)WS_EX_TOOLWINDOW, WindowClass.Value, "", WS_POPUP, 0, 0, 0, 0, 0, 0, 0, 0);

            bool windows = what.HasFlag(TaskbarWatch.Windows);
            bool surfaces = (what & (TaskbarWatch.Start | TaskbarWatch.Search | TaskbarWatch.TaskView)) != 0;
            // Explorer's own windows always matter: a plugged-in monitor gets a new taskbar.
            Hook(EVENT_OBJECT_DESTROY, windows ? EVENT_OBJECT_REORDER : EVENT_OBJECT_HIDE, windows ? 0 : _explorer);
            if (windows || surfaces)
            {
                Hook(EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED, 0);
                Hook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, 0);
            }
            if (windows)
            {
                Hook(EVENT_SYSTEM_MOVESIZEEND, EVENT_SYSTEM_MOVESIZEEND, 0);
                Hook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, 0);
                _shellHook = RegisterWindowMessage("SHELLHOOK");
                ChangeWindowMessageFilterEx(_window, _shellHook, MSGFLT_ALLOW, 0); // Explorer may have fewer rights than we do
                RegisterShellHookWindow(_window);
            }
            if (what.HasFlag(TaskbarWatch.BatterySaver))
                _powerNotification = RegisterPowerSettingNotification(_window, GUID_POWER_SAVING_STATUS, 0);
        }

        private void Hook(uint first, uint last, uint process)
        {
            var h = SetWinEventHook(first, last, 0, _onEvent, process, 0, WINEVENT_OUTOFCONTEXT);
            if (h != 0) _hooks.Add(h);
        }

        /// <summary>
        /// Hears about size and place from exactly these threads. Not only from the active window's: a program can maximize a
        /// window in the background. More threads don't mean more work, because the mouse is over one window at a time.
        /// </summary>
        private void Follow(HashSet<uint> threads)
        {
            foreach (var (thread, hook) in _followed.Where(f => !threads.Contains(f.Key)).ToList())
            {
                UnhookWinEvent(hook);
                _followed.Remove(thread);
            }
            foreach (var thread in threads)
            {
                if (thread == 0 || _followed.ContainsKey(thread)) continue;
                var hook = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, 0, _onEvent, 0, thread, WINEVENT_OUTOFCONTEXT);
                if (hook != 0) _followed.Add(thread, hook);
            }
        }

        public void Dispose()
        {
            foreach (var h in _hooks) UnhookWinEvent(h);
            _hooks.Clear();
            Follow([]);
            if (_powerNotification != 0) UnregisterPowerSettingNotification(_powerNotification);
            if (_window != 0)
            {
                if (_shellHook != 0) DeregisterShellHookWindow(_window);
                DestroyWindow(_window);
            }
            if (s_current == this) s_current = null;
        }

        /// <summary>
        /// Until an event, <paramref name="wake"/> or the given time (null = forever). Events that come right after the last
        /// ones wait up to <see cref="BatchMs"/> to be handled together, so a moving mouse wakes this thread at most 50 times
        /// a second; the first event after a pause is handled at once.
        /// </summary>
        public void Sleep(WaitHandle wake, int? ms)
        {
            if (wake.WaitOne(Math.Min(ms ?? BatchMs, BatchMs)) || ms <= BatchMs) return;
            ms -= BatchMs;
            nint handle = wake.SafeWaitHandle.DangerousGetHandle();
            MsgWaitForMultipleObjectsEx(1, &handle, ms is { } t ? (uint)t : INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        }

        /// <summary>True when something happened that may change a situation.</summary>
        public bool HandleEvents()
        {
            while (PeekMessage(out var m, 0, 0, 0, PM_REMOVE)) DispatchMessage(m);
            bool dirty = _dirty;
            _dirty = false;
            return dirty;
        }

        /// <summary>Runs inside a Windows callback: only a few cheap questions, and nothing that could throw.</summary>
        private void OnEvent(nint hook, uint evt, nint hwnd, int idObject, int idChild, uint thread, uint time)
        {
            if (_dirty) return;
            if (evt == EVENT_OBJECT_REORDER)
            {
                _dirty = hwnd == _desktop;
                return;
            }
            if (hwnd == 0 || idObject != OBJID_WINDOW || idChild != 0) return; // the mouse cursor ends here
            _dirty = evt switch
            {
                EVENT_OBJECT_DESTROY or EVENT_OBJECT_HIDE or EVENT_OBJECT_CLOAKED => _counted.Contains(hwnd),
                EVENT_OBJECT_LOCATIONCHANGE => IsZoomed(hwnd) != _zoomed.Contains(hwnd) && IsWindowVisible(hwnd) && GetAncestor(hwnd, GA_PARENT) == _desktop,
                EVENT_OBJECT_SHOW or EVENT_OBJECT_UNCLOAKED => GetAncestor(hwnd, GA_PARENT) == _desktop && MayMatter(hwnd),
                _ => true,
            };
        }

        /// <summary>Skips tooltips and the like; Explorer's tool windows include the taskbars.</summary>
        private bool MayMatter(nint hwnd) =>
            (GetWindowLongPtr(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) == 0
            || (GetWindowThreadProcessId(hwnd, out var pid) != 0 && pid == _explorer);

        [UnmanagedCallersOnly(CallConvs = [typeof(System.Runtime.CompilerServices.CallConvStdcall)])]
        private static nint OnMessage(nint hwnd, uint msg, nint wParam, nint lParam)
        {
            if (s_current is { } s && hwnd == s._window)
            {
                if (msg is WM_DISPLAYCHANGE or WM_POWERBROADCAST
                    || (msg == s._shellHook && msg != 0 && (wParam & 0x7FFF) == HSHELL_MONITORCHANGED))
                    s._dirty = true;
            }
            return DefWindowProc(hwnd, msg, wParam, lParam);
        }

        // ---------- reading ----------

        public TaskbarReading[] Read()
        {
            _counted.Clear();
            var taskbars = new List<(nint Window, nint Monitor)>();
            foreach (var cls in (string[])["Shell_TrayWnd", "Shell_SecondaryTrayWnd"])
            {
                for (nint h = 0; (h = FindWindowEx(0, h, cls, null)) != 0 && _counted.Add(h);)
                {
                    if (GetWindowThreadProcessId(h, out var pid) != 0 && pid == _explorer)
                        taskbars.Add((h, MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST)));
                }
            }

            var windows = new List<WindowFacts>();
            var threads = new HashSet<uint>();
            var covers = new Dictionary<nint, bool>();
            _zoomed.Clear();
            if (_what.HasFlag(TaskbarWatch.Windows))
            {
                EnumWindows((h, _) =>
                {
                    if (!IsWindowVisible(h) || Describe(h) is not { } facts) return true;
                    if (facts.Maximized) _zoomed.Add(h);
                    if (facts.IsOpenWindow)
                    {
                        windows.Add(facts);
                        _counted.Add(h);
                    }
                    if (facts.CanTurnMaximized)
                        threads.Add(GetWindowThreadProcessId(h, out uint pid));
                    return true;
                }, 0);
            }
            if ((_what & (TaskbarWatch.Start | TaskbarWatch.Search)) != 0)
            {
                foreach (var (h, facts) in Surfaces(WindowFacts.ShellSurfaceClass))
                {
                    if (!facts.IsOpenStart && !facts.IsOpenSearch) continue;
                    windows.Add(facts);
                    _counted.Add(h);
                }
            }
            if (_what.HasFlag(TaskbarWatch.TaskView))
            {
                foreach (var (h, facts) in Surfaces(WindowFacts.ExplorerSurfaceClass))
                {
                    if (!facts.IsOpenTaskView) continue;
                    // Decided when it appears, because Alt is released a moment before the list of Alt+Tab is gone.
                    bool altTab = _covers.TryGetValue(h, out var known) ? known : GetAsyncKeyState(VK_MENU) < 0;
                    covers.Add(h, altTab);
                    windows.Add(facts with { AltTab = altTab });
                    _counted.Add(h);
                }
            }
            _covers = covers;
            Follow(_what.HasFlag(TaskbarWatch.Maximized) ? threads : []);

            bool saver = _what.HasFlag(TaskbarWatch.BatterySaver) && GetSystemPowerStatus(out var power) && power.SystemStatusFlag == 1;
            return TaskbarSituationRules.Combine(taskbars, windows, saver);
        }

        /// <summary>EnumWindows leaves out Windows' own surfaces such as start and search (observed), so they are asked for by class.</summary>
        private List<(nint Window, WindowFacts Facts)> Surfaces(string cls)
        {
            var found = new List<(nint, WindowFacts)>();
            var seen = new HashSet<nint>(); // the order can change while looking
            for (nint h = 0; (h = FindWindowEx(0, h, cls, null)) != 0 && seen.Add(h);)
            {
                if (IsWindowVisible(h) && Describe(h) is { } facts) found.Add((h, facts));
            }
            return found;
        }

        private WindowFacts? Describe(nint h)
        {
            if (GetWindowThreadProcessId(h, out var pid) == 0 || !GetWindowRect(h, out var r)) return null;
            DwmGetWindowAttribute(h, DWMWA_CLOAKED, out int cloaked, sizeof(int));
            var cls = new StringBuilder(256);
            GetClassName(h, cls, cls.Capacity);
            var name = cls.ToString();
            return new WindowFacts(
                Visible: true,
                Minimized: IsIconic(h),
                Maximized: IsZoomed(h),
                Cloaked: cloaked != 0,
                Empty: r.Right <= r.Left || r.Bottom <= r.Top,
                OfExplorer: pid == _explorer,
                Style: GetWindowLongPtr(h, GWL_STYLE),
                ExStyle: GetWindowLongPtr(h, GWL_EXSTYLE),
                Monitor: MonitorFromWindow(h, MONITOR_DEFAULTTONULL),
                ClassName: name)
            {
                Exe = name == WindowFacts.ShellSurfaceClass ? ExeName(pid) : "",
                CoversMonitor = name == WindowFacts.ExplorerSurfaceClass && CoversMonitor(h, r),
            };
        }

        private static bool CoversMonitor(nint h, RECT r)
        {
            var info = new MONITORINFOEX { cbSize = Marshal.SizeOf<MONITORINFOEX>() };
            if (!GetMonitorInfo(MonitorFromWindow(h, MONITOR_DEFAULTTONULL), ref info)) return false;
            var m = info.rcMonitor;
            return r.Left <= m.Left && r.Top <= m.Top && r.Right >= m.Right && r.Bottom >= m.Bottom;
        }

        private string ExeName(uint pid)
        {
            if (_exeNames.TryGetValue(pid, out var known)) return known;
            var name = "";
            var process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid);
            if (process != 0)
            {
                var sb = new StringBuilder(1024);
                uint size = (uint)sb.Capacity;
                if (QueryFullProcessImageName(process, 0, sb, ref size)) name = Path.GetFileName(sb.ToString());
                CloseHandle(process);
            }
            return _exeNames[pid] = name;
        }

        // ---------- Win32 used only here ----------

        /// <summary>Registered once per process and never removed.</summary>
        private static readonly Lazy<string> WindowClass = new(() =>
        {
            const string name = "WindowFix taskbar sensor";
            fixed (char* p = name)
            {
                var c = new WNDCLASSEX { cbSize = (uint)sizeof(WNDCLASSEX), lpfnWndProc = &OnMessage, lpszClassName = p };
                if (RegisterClassEx(c) == 0) throw new System.ComponentModel.Win32Exception(Marshal.GetLastPInvokeError());
            }
            return name;
        });

        private const uint EVENT_SYSTEM_FOREGROUND = 0x0003;
        private const uint EVENT_OBJECT_HIDE = 0x8003, EVENT_OBJECT_REORDER = 0x8004;
        private const uint EVENT_OBJECT_CLOAKED = 0x8017, EVENT_OBJECT_UNCLOAKED = 0x8018;
        private const uint WM_DISPLAYCHANGE = 0x007E, WM_POWERBROADCAST = 0x0218;
        private const int HSHELL_MONITORCHANGED = 16;
        private const uint WS_POPUP = 0x80000000;
        private const int GWL_STYLE = -16;
        private const uint GA_PARENT = 1;
        private const int VK_MENU = 0x12;
        private const uint MONITOR_DEFAULTTONULL = 0, MONITOR_DEFAULTTONEAREST = 2;
        private const uint MSGFLT_ALLOW = 1;
        private const uint INFINITE = 0xFFFFFFFF, QS_ALLINPUT = 0x04FF, MWMO_INPUTAVAILABLE = 0x0004, PM_REMOVE = 1;
        private static readonly Guid GUID_POWER_SAVING_STATUS = new("E00958C0-C213-4ACE-AC77-FECCED2EEEA5");

        [StructLayout(LayoutKind.Sequential)]
        private struct WNDCLASSEX
        {
            public uint cbSize, style;
            public delegate* unmanaged[Stdcall]<nint, uint, nint, nint, nint> lpfnWndProc;
            public int cbClsExtra, cbWndExtra;
            public nint hInstance, hIcon, hCursor, hbrBackground;
            public char* lpszMenuName, lpszClassName;
            public nint hIconSm;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct MSG { public nint hwnd; public uint message; public nint wParam, lParam; public uint time; public int x, y; }

        [StructLayout(LayoutKind.Sequential)]
        private struct SYSTEM_POWER_STATUS
        {
            public byte ACLineStatus, BatteryFlag, BatteryLifePercent, SystemStatusFlag;
            public uint BatteryLifeTime, BatteryFullLifeTime;
        }

        [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)] private static extern ushort RegisterClassEx(in WNDCLASSEX c);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern nint CreateWindowEx(uint exStyle, string cls, string title, uint style, int x, int y, int w, int h, nint parent, nint menu, nint instance, nint param);
        [DllImport("user32.dll")] private static extern bool DestroyWindow(nint hwnd);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern nint DefWindowProc(nint hwnd, uint msg, nint wParam, nint lParam);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern bool PeekMessage(out MSG m, nint hwnd, uint min, uint max, uint remove);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern nint DispatchMessage(in MSG m);
        [DllImport("user32.dll")] private static extern uint MsgWaitForMultipleObjectsEx(uint count, nint* handles, uint ms, uint wakeMask, uint flags);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern uint RegisterWindowMessage(string name);
        [DllImport("user32.dll")] private static extern bool RegisterShellHookWindow(nint hwnd);
        [DllImport("user32.dll")] private static extern bool DeregisterShellHookWindow(nint hwnd);
        [DllImport("user32.dll")] private static extern bool ChangeWindowMessageFilterEx(nint hwnd, uint message, uint action, nint status);
        [DllImport("user32.dll")] private static extern nint RegisterPowerSettingNotification(nint recipient, in Guid setting, uint flags);
        [DllImport("user32.dll")] private static extern bool UnregisterPowerSettingNotification(nint handle);
        [DllImport("kernel32.dll")] private static extern bool GetSystemPowerStatus(out SYSTEM_POWER_STATUS status);
        [DllImport("user32.dll")] private static extern nint GetDesktopWindow();
        [DllImport("user32.dll")] private static extern short GetAsyncKeyState(int key);
        [DllImport("user32.dll")] private static extern nint MonitorFromWindow(nint hwnd, uint flags);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern nint FindWindowEx(nint parent, nint after, string cls, string? title);
    }
}
