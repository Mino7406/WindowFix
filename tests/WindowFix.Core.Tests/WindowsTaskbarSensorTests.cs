using System.Runtime.InteropServices;
using WindowFix.Core.Taskbar;

namespace WindowFix.Core.Tests;

/// <summary>With the real Windows events, but only listening: nothing is changed.</summary>
public sealed class WindowsTaskbarSensorTests
{
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern nint FindWindow(string className, string? title);

    [Fact]
    public async Task Changed_ComesFromAThreadAheadOfBusyPrograms()
    {
        var priority = new TaskCompletionSource<ThreadPriority>();
        using var sensor = new WindowsTaskbarSensor();
        sensor.Changed += _ => priority.TrySetResult(Thread.CurrentThread.Priority);

        sensor.Watch(TaskbarWatch.BatterySaver, FindWindow("Shell_TrayWnd", null));

        Assert.Equal(ThreadPriority.Highest, await priority.Task.WaitAsync(TimeSpan.FromSeconds(5)));
    }

    [Fact]
    public void Watch_StoppedAndAskedForTheSameRightAway_ReportsAgain()
    {
        // Switching the feature off and on: the controller has forgotten the situation and needs it once more.
        nint taskbar = FindWindow("Shell_TrayWnd", null);
        using var reported = new AutoResetEvent(false);
        using var sensor = new WindowsTaskbarSensor();
        sensor.Changed += _ => reported.Set();
        sensor.Watch(TaskbarWatch.BatterySaver, taskbar);
        Assert.True(reported.WaitOne(5000), "no first report");

        for (int i = 0; i < 20; i++)
        {
            Thread.Sleep(100); // the sensor is asleep again
            reported.Reset();
            sensor.Watch(TaskbarWatch.None, 0);
            sensor.Watch(TaskbarWatch.BatterySaver, taskbar);
            Assert.True(reported.WaitOne(2000), $"no report in round {i}");
        }
    }
}
