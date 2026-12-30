using System.Diagnostics;
using System.Windows.Forms;
using WindowFix.Core.Apply;
using WindowFix.Core.Lock;
using WindowFix.Core.Model;
using WindowFix.Core.Tests.Fakes;
using static WindowFix.Core.Platform.NativeMethods;
using static WindowFix.Core.Tests.Fakes.FakeWindowSystem;

namespace WindowFix.Core.Tests;

/// <summary>
/// Which window the lock holds as windows come and go. The events are handed to the service directly, but the windows
/// are real (never shown) ones, because the service asks Windows whether a handle is a top-level window.
/// </summary>
public sealed class WinEventLockServiceTests
{
    private static readonly PixelRect Target = new(1912, 0, 2003, 1210);
    private static readonly PixelRect Elsewhere = new(100, 100, 1589, 962);

    [Theory]
    [InlineData(1000u, 1100u)]
    [InlineData(uint.MaxValue - 50, 49u)] // Windows' event time starts over after 49.7 days
    public void SplashClosesJustAfterTheMainWindowShowed_MainWindowIsHeld(uint shown, uint closed) => OnUiThread(f =>
    {
        f.Service.Start(f.TrackerHolding(f.First));

        f.Show(f.Second, shown);
        f.Close(f.First, closed);

        f.PumpUntil(() => f.Ws.Placements.Count > 0);
        Assert.Equal((f.Second, Target, false), Assert.Single(f.Ws.Placements));
        Assert.Contains(f.Second, f.Tracker.Bound.Keys);
    });

    [Fact]
    public void LockRearmedWhileBothAreOpen_MainWindowIsStillHeld() => OnUiThread(f =>
    {
        f.Service.Start(f.TrackerHolding(f.First));
        f.Show(f.Second, 1000);

        f.Service.Start(f.TrackerHolding(f.First)); // the boot restore ends by arming the lock again
        f.Close(f.First, 1100);

        f.PumpUntil(() => f.Ws.Placements.Count > 0);
        Assert.Contains(f.Second, f.Tracker.Bound.Keys);
    });

    [Fact]
    public void HeldWindowClosed_AnotherWindowOpenForLong_IsLeftAlone() => OnUiThread(f =>
    {
        // e.g. two browser windows: closing the held one must not pull the other one into its place
        f.Service.Start(f.TrackerHolding(f.First));

        f.Show(f.Second, 1000);
        f.Close(f.First, 61_000);

        f.PumpFor(TimeSpan.FromMilliseconds(800));
        Assert.Empty(f.Ws.Placements);
        Assert.Empty(f.Tracker.Bound);
    });

    private static void OnUiThread(Action<Fixture> test)
    {
        Exception? failure = null;
        var thread = new Thread(() =>
        {
            try
            {
                using var f = new Fixture();
                test(f);
            }
            catch (Exception ex)
            {
                failure = ex;
            }
        });
        thread.SetApartmentState(ApartmentState.STA);
        thread.Start();
        thread.Join();
        if (failure is not null) System.Runtime.ExceptionServices.ExceptionDispatchInfo.Throw(failure);
    }

    private sealed class Fixture : IDisposable
    {
        private readonly Form _first = new();
        private readonly Form _second = new();
        private readonly WindowEntry _entry = new()
        {
            Match = new WindowMatch { ExeName = "Discord.exe" },
            Monitor = new MonitorRef { DevicePath = "dev-secondary", Width = 2560, Height = 1440 },
            Rect = new RelRect(-8, 0, 2003, 1210),
        };

        public Fixture()
        {
            First = _first.Handle; // creating a handle also gives this thread its SynchronizationContext
            Second = _second.Handle;
            Service = new WinEventLockService(Ws);
            Ws.Add(Win(First, "Discord.exe", Target));
        }

        public FakeWindowSystem Ws { get; } = TwoMonitors();
        public WinEventLockService Service { get; }
        public LockTracker Tracker { get; private set; } = null!;
        public nint First { get; }
        public nint Second { get; }

        public LockTracker TrackerHolding(nint hwnd)
        {
            Tracker = new LockTracker(new Preset { Name = "p", Windows = [_entry] }, Ws.GetMonitors, new SnapBackPolicy(new FakeClock()));
            Tracker.BindInitial([new EntryResult(_entry.Id, ApplyOutcome.Applied, hwnd)]);
            return Tracker;
        }

        public void Show(nint hwnd, uint time)
        {
            Ws.Add(Win(hwnd, "Discord.exe", Elsewhere));
            Service.OnEvent(0, EVENT_OBJECT_SHOW, hwnd, OBJID_WINDOW, 0, 0, time);
        }

        public void Close(nint hwnd, uint time)
        {
            Ws.Windows.RemoveAll(w => w.Handle == hwnd);
            Service.OnEvent(0, EVENT_OBJECT_DESTROY, hwnd, OBJID_WINDOW, 0, 0, time);
        }

        public void PumpFor(TimeSpan time) => Pump(() => false, time);

        public void PumpUntil(Func<bool> done) => Pump(done, TimeSpan.FromSeconds(3));

        private static void Pump(Func<bool> done, TimeSpan max)
        {
            var clock = Stopwatch.StartNew();
            while (!done() && clock.Elapsed < max)
            {
                Application.DoEvents();
                Thread.Sleep(10);
            }
        }

        public void Dispose()
        {
            Service.Dispose();
            _first.Dispose();
            _second.Dispose();
        }
    }
}
