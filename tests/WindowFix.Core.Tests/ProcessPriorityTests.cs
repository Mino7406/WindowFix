using System.Diagnostics;
using WindowFix.Core.Startup;

namespace WindowFix.Core.Tests;

/// <summary>Changes the priority of the test process itself for a moment.</summary>
public sealed class ProcessPriorityTests : IDisposable
{
    private readonly (ProcessPriorityClass Cpu, int Disk, int Memory) _before = ProcessPriority.Read();

    public void Dispose() => ProcessPriority.Set(_before.Cpu, _before.Disk, _before.Memory);

    [Fact]
    public void RaiseToNormal_StartedByTaskScheduler_GetsWhatOtherProgramsHave()
    {
        ProcessPriority.Set(ProcessPriorityClass.BelowNormal, disk: 1, memory: 2); // measured on a real "always admin" start
        Assert.Equal((ProcessPriorityClass.BelowNormal, 1, 2), ProcessPriority.Read());

        Assert.True(ProcessPriority.RaiseToNormal());

        Assert.Equal((ProcessPriorityClass.Normal, 2, 5), ProcessPriority.Read());
    }

    [Fact]
    public void RaiseToNormal_OnlyDiskAndMemoryLow_RaisesThose()
    {
        ProcessPriority.Set(ProcessPriorityClass.Normal, disk: 1, memory: 2);

        Assert.True(ProcessPriority.RaiseToNormal());

        Assert.Equal((ProcessPriorityClass.Normal, 2, 5), ProcessPriority.Read());
    }

    [Fact]
    public void RaiseToNormal_NormalOrHigher_ChangesNothing()
    {
        ProcessPriority.Set(ProcessPriorityClass.AboveNormal, disk: 2, memory: 5);

        Assert.False(ProcessPriority.RaiseToNormal());

        Assert.Equal((ProcessPriorityClass.AboveNormal, 2, 5), ProcessPriority.Read());
    }
}
