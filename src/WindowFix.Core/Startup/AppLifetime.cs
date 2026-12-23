namespace WindowFix.Core.Startup;

/// <summary>
/// When the process may end. Spec: background only while something needs a live process (the lock, or the transparent
/// taskbar, which goes back to normal when WindowFix ends); closing the window with both off exits.
/// </summary>
public static class AppLifetime
{
    public static bool ExitOnMainWindowClose(bool lockEnabled, bool taskbarEnabled, bool startupRunning) =>
        !lockEnabled && !taskbarEnabled && !startupRunning;

    /// <summary>For moments when nothing is left to do (lock switched off from the tray, boot restore finished).</summary>
    public static bool ExitWhenIdle(bool lockEnabled, bool taskbarEnabled, bool startupRunning, bool mainVisible) =>
        ExitOnMainWindowClose(lockEnabled, taskbarEnabled, startupRunning) && !mainVisible;
}
