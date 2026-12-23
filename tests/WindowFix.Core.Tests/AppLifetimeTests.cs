using WindowFix.Core.Startup;

namespace WindowFix.Core.Tests;

public sealed class AppLifetimeTests
{
    [Theory]
    [InlineData(false, false, false, true)]  // nothing on, nothing running → closing the window ends the app (spec)
    [InlineData(true, false, false, false)]  // lock on → keep guarding in the background
    [InlineData(false, true, false, false)]  // transparent taskbar on → it would go back to normal if we ended
    [InlineData(false, false, true, false)]  // boot restore still running → finish it first
    [InlineData(true, true, true, false)]
    public void ExitOnMainWindowClose(bool lockEnabled, bool taskbarEnabled, bool startupRunning, bool expected)
    {
        Assert.Equal(expected, AppLifetime.ExitOnMainWindowClose(lockEnabled, taskbarEnabled, startupRunning));
    }

    [Theory]
    [InlineData(false, false, false, false, true)]  // lock turned off from the tray while the window is hidden → exit
    [InlineData(false, false, false, true, false)]  // user has the window open → never pull it away
    [InlineData(true, false, false, false, false)]
    [InlineData(false, true, false, false, false)]  // lock off from the tray, taskbar still on → stay
    [InlineData(false, false, true, false, false)]
    public void ExitWhenIdle(bool lockEnabled, bool taskbarEnabled, bool startupRunning, bool mainVisible, bool expected)
    {
        Assert.Equal(expected, AppLifetime.ExitWhenIdle(lockEnabled, taskbarEnabled, startupRunning, mainVisible));
    }
}
