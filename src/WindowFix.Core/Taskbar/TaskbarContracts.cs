using WindowFix.Core.Model;

namespace WindowFix.Core.Taskbar;

/// <summary>What the taskbar background should look like. <paramref name="TintArgb"/> is 0xAARRGGBB.</summary>
public readonly record struct TaskbarAppearance(TaskbarStyle Style, uint TintArgb, bool HideTopLine)
{
    /// <summary>
    /// Black on a dark taskbar, white on a light one, so icons and the clock stay readable.
    /// <paramref name="lightTaskbar"/> is Windows' taskbar theme (SystemUsesLightTheme), not the app theme.
    /// </summary>
    public static TaskbarAppearance From(AppSettings s, bool lightTaskbar)
    {
        uint alpha = (uint)Math.Round(Math.Clamp(s.TaskbarStrength, 0, 100) * 255 / 100.0);
        return new(s.TaskbarStyle, (alpha << 24) | (lightTaskbar ? 0xFFFFFFu : 0u), s.TaskbarHideTopLine);
    }
}

public enum TaskbarResult
{
    Applied,
    /// <summary>Windows older than 11 22H2 (build 22621).</summary>
    Unsupported,
    /// <summary>TranslucentTB is running; nothing was changed.</summary>
    OtherToolRunning,
    /// <summary>Explorer still holds the DLL of another WindowFix version.</summary>
    RestartNeeded,
    /// <summary>Could not be applied, or Explorer kept restarting.</summary>
    Failed,
}

/// <summary>Thin wrapper over WindowFixTaskbar.dll and the system checks. Int results are HRESULTs (see wf_taskbar.h).</summary>
public interface ITaskbarEngine
{
    bool IsSupported { get; }
    bool IsOtherToolRunning();
    /// <summary>Shell_TrayWnd owned by explorer.exe, or 0 when there is none right now.</summary>
    nint FindTaskbar();
    int Attach(nint taskbar, int hostPid, int timeoutMs);
    int Apply(TaskbarAppearance appearance);
    int Restore();
}

/// <summary>All members may be called from the UI thread and never block it.</summary>
public interface ITaskbarController : IDisposable
{
    bool IsSupported { get; }
    /// <summary>Raised on a background thread after every attempt, including ones after an Explorer restart.</summary>
    event Action<TaskbarResult>? Completed;
    /// <summary>Calls made while one is running collapse into the latest appearance (slider drags).</summary>
    Task<TaskbarResult> ApplyAsync(TaskbarAppearance appearance);
    Task RestoreAsync();
    /// <summary>Call on the "TaskbarCreated" window message: Explorer restarted, so attach and apply again.</summary>
    void OnTaskbarCreated();
}

public static class TaskbarControllers
{
    /// <summary>The controller the app uses. Placeholder until the core task replaces the body.</summary>
    public static ITaskbarController CreateDefault() => new UnavailableTaskbarController();

    private sealed class UnavailableTaskbarController : ITaskbarController
    {
        public bool IsSupported => false;
        public event Action<TaskbarResult>? Completed;
        public Task<TaskbarResult> ApplyAsync(TaskbarAppearance appearance)
        {
            Completed?.Invoke(TaskbarResult.Unsupported);
            return Task.FromResult(TaskbarResult.Unsupported);
        }
        public Task RestoreAsync() => Task.CompletedTask;
        public void OnTaskbarCreated() { }
        public void Dispose() { }
    }
}
