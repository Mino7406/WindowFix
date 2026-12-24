using System.Runtime.InteropServices;
using System.Windows.Interop;
using System.Windows.Threading;
using WindowFix.Core.Model;
using WindowFix.Core.Taskbar;

namespace WindowFix;

/// <summary>
/// "투명 작업표시줄 켜기": connects the settings card and Windows' own events (Explorer restart, transparency effects) to the
/// controller. Everything here runs on the UI thread and returns at once; the controller works in the background.
/// While the feature has never been switched on it does nothing at all (no hidden window, no controller calls).
/// </summary>
public sealed class TaskbarFeature : IDisposable
{
    private readonly ITaskbarController _controller;
    private readonly Func<AppSettings> _settings;
    private readonly Action _save;
    private readonly Action _turnedOff;
    private readonly Dispatcher _dispatcher = Dispatcher.CurrentDispatcher;
    private HwndSource? _listener;
    private uint _taskbarCreated;
    /// <summary>Number of the newest apply or restore; the outcome of an older one no longer matters.</summary>
    private int _request;
    private bool _applying;
    private bool _used;
    private bool _stopped;
    private bool _transparency;
    private TaskbarState? _preview;

    /// <param name="save">Saves the settings.</param>
    /// <param name="turnedOff">Called after the feature switched itself off (it could not be applied).</param>
    public TaskbarFeature(ITaskbarController controller, Func<AppSettings> settings, Action save, Action turnedOff)
    {
        _controller = controller;
        _settings = settings;
        _save = save;
        _turnedOff = turnedOff;
        // Always posted, never run in place: the event comes from a background thread.
        _controller.Completed += r => _dispatcher.BeginInvoke(() =>
        {
            if (!_applying) OnResult(r); // else our own request is still running and reports for itself
        });
    }

    public bool IsSupported => _controller.IsSupported;

    public bool IsEnabled => _settings().TaskbarEnabled;

    /// <summary>The saved looks. Change them through <see cref="Edit"/>.</summary>
    public TaskbarLooks Looks => _settings().TaskbarLooks;

    /// <summary>Outcome of the last attempt; null while the first one runs and after the user switched it off.</summary>
    public TaskbarResult? LastResult { get; private set; }

    /// <summary>The card's message may have changed (raised on the UI thread).</summary>
    public event Action? Changed;

    /// <summary>What the card tells the user, or "" when there is nothing to say.</summary>
    public string Notice
    {
        get
        {
            bool solidGlass = IsEnabled && !TaskbarTheme.TransparencyEnabled() && Enum.GetValues<TaskbarState>().Any(ShowsGlass);
            var last = LastResult ?? (_settings().TaskbarFailed ? TaskbarResult.Failed : null); // maybe from an earlier run
            return NoticeFor(IsSupported ? last : TaskbarResult.Unsupported, solidGlass);
        }
    }

    /// <summary>A situation counts when it is in use, or being edited and so previewed right now.</summary>
    private bool ShowsGlass(TaskbarState state)
    {
        var look = Looks.For(state);
        return TaskbarTheme.IsGlass(look.Style) && (state == TaskbarState.Desktop || look.Enabled || state == _preview);
    }

    /// <summary>For the note next to the look of this situation.</summary>
    public GlassLoss LossOf(TaskbarState state) => TaskbarTheme.LossOf(Looks.For(state), TaskbarTheme.TransparencyEnabled());

    private static string NoticeFor(TaskbarResult? result, bool solidGlass) => result switch
    {
        TaskbarResult.Unsupported => "윈도우 11 22H2 이상에서 쓸 수 있어요.",
        TaskbarResult.OtherToolRunning => "TranslucentTB가 켜져 있어요. TranslucentTB를 끈 뒤 이 스위치를 다시 켜 주세요.",
        TaskbarResult.RestartNeeded => "컴퓨터를 다시 시작하면 적용돼요.",
        TaskbarResult.Failed => "작업표시줄을 바꾸지 못해서 껐어요. 다시 켜 보고, 계속 안 되면 컴퓨터를 다시 시작해 주세요.",
        _ => solidGlass ? "Windows 투명 효과가 꺼져 있어서 흐림과 아크릴을 쓸 수 없어요. Windows 설정 > 개인 설정 > 색에서 켤 수 있어요." : "",
    };

    // ---------- from the app and the settings card ----------

    /// <summary>Applies the saved look if it is switched on. At boot call it only once the shell is ready.</summary>
    public void Start()
    {
        _stopped = false;
        Apply();
    }

    public void SetEnabled(bool on)
    {
        _settings().SwitchTaskbar(on);
        LastResult = null;
        if (on) Apply(); else Restore();
        _save();
    }

    /// <summary>Changes the look of one situation and shows it right away.</summary>
    /// <param name="save">False on every step of a drag; call <see cref="Save"/> when it is over.</param>
    public void Edit(TaskbarState state, Action<TaskbarLook> change, bool save)
    {
        change(Looks.For(state));
        Apply();
        if (save) _save();
    }

    /// <summary>Shows the look of this situation on every taskbar while the user edits it; null goes back to the real one.</summary>
    public void Preview(TaskbarState? state)
    {
        if (_preview == state || state is not null && (!IsEnabled || _stopped)) return;
        _preview = state;
        _controller.Preview(state);
    }

    public void Save() => _save();

    /// <summary>
    /// The app is about to end: put the original taskbar back, waiting at most <paramref name="max"/>. If that is not
    /// enough, the DLL in Explorer does it by itself once this process is gone.
    /// </summary>
    public void Stop(TimeSpan max)
    {
        if (!_used || _stopped) return;
        _stopped = true;
        _request++;
        _applying = false;
        Preview(null);
        try
        {
            // from a pool thread: this thread is blocked below, so nothing in there may depend on it
            Task.Run(_controller.RestoreAsync).Wait(max);
        }
        catch (AggregateException ex)
        {
            App.LogError(ex);
        }
    }

    public void Dispose()
    {
        _stopped = true;
        _listener?.Dispose();
        _listener = null;
        _controller.Dispose();
    }

    // ---------- apply / restore ----------

    private void Apply()
    {
        if (!_settings().TaskbarEnabled || _stopped) return;
        _used = true;
        Listen();
        _transparency = TaskbarTheme.TransparencyEnabled();
        _applying = true;
        int request = ++_request;
        // Posted even when the task is already done, so callers never see the settings change under them.
        _controller.ApplyAsync(_settings().TaskbarLooks).ContinueWith(t => _dispatcher.BeginInvoke(() =>
        {
            if (request != _request) return;
            _applying = false;
            if (t.IsCanceled) return;
            if (t.Exception is { } ex) App.LogError(ex);
            OnResult(t.IsFaulted ? TaskbarResult.Failed : t.Result);
        }), TaskScheduler.Default);
    }

    private void Restore()
    {
        _request++;
        _applying = false;
        Preview(null);
        if (_used) _ = _controller.RestoreAsync();
    }

    private void OnResult(TaskbarResult result)
    {
        var s = _settings();
        if (!s.TaskbarEnabled || _stopped) return; // switched off meanwhile
        bool changed = LastResult != result;
        LastResult = result;
        if (result is TaskbarResult.Failed or TaskbarResult.Unsupported)
        {
            if (result == TaskbarResult.Failed) s.TaskbarGaveUp(); else s.SwitchTaskbar(false);
            Restore(); // off means the original look, also when only some of the taskbars were changed
            _save();
            Changed?.Invoke();
            _turnedOff();
        }
        else if (changed)
        {
            Changed?.Invoke();
        }
    }

    // ---------- Windows events ----------

    /// <summary>
    /// A hidden top-level window for two broadcasts (message-only windows don't get those): Explorer made a new taskbar,
    /// and a Windows setting changed. Both are let through explicitly, because Explorer runs with normal rights and
    /// Windows drops its messages when WindowFix runs as admin.
    /// </summary>
    private void Listen()
    {
        if (_listener is not null) return;
        _taskbarCreated = RegisterWindowMessage("TaskbarCreated");
        _listener = new HwndSource(new HwndSourceParameters("WindowFix taskbar listener")
        {
            WindowStyle = unchecked((int)0x80000000), // WS_POPUP, never shown
            ExtendedWindowStyle = 0x08000080, // WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW
            Width = 0,
            Height = 0,
        });
        _listener.AddHook(OnMessage);
        ChangeWindowMessageFilterEx(_listener.Handle, _taskbarCreated, MSGFLT_ALLOW, 0);
        ChangeWindowMessageFilterEx(_listener.Handle, WM_SETTINGCHANGE, MSGFLT_ALLOW, 0);
    }

    private nint OnMessage(nint hwnd, int msg, nint wParam, nint lParam, ref bool handled)
    {
        // Posted, so the sender (Explorer, Windows settings) is never kept waiting.
        if (_taskbarCreated != 0 && (uint)msg == _taskbarCreated)
            _dispatcher.BeginInvoke(() => { if (_settings().TaskbarEnabled && !_stopped) _controller.OnTaskbarCreated(); });
        else if (msg == WM_SETTINGCHANGE)
            _dispatcher.BeginInvoke(OnWindowsSettingChanged);
        return 0;
    }

    /// <summary>
    /// Sent for every kind of Windows setting. Only the transparency effects matter here: they decide whether glass can be
    /// drawn and whether the card has to explain why not. Light and dark mode don't, colours are the user's own.
    /// </summary>
    private void OnWindowsSettingChanged()
    {
        if (!IsEnabled || _stopped || _transparency == TaskbarTheme.TransparencyEnabled()) return;
        Apply();
        Changed?.Invoke();
    }

    private const int WM_SETTINGCHANGE = 0x001A;
    private const uint MSGFLT_ALLOW = 1;

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern uint RegisterWindowMessage(string name);

    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool ChangeWindowMessageFilterEx(nint hwnd, uint message, uint action, nint filterStatus);
}
