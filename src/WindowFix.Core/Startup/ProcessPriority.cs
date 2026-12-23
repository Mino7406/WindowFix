using System.Diagnostics;
using System.Runtime.InteropServices;

namespace WindowFix.Core.Startup;

/// <summary>
/// Task Scheduler starts its programs with a below-normal CPU priority and low disk and memory priorities (task priority
/// 7, which schtasks.exe can't change). "Always admin" starts WindowFix that way: whenever other programs kept the CPU
/// busy its window froze for 5-10 seconds, and the apps it opened inherited the low priority.
/// </summary>
public static class ProcessPriority
{
    internal const int NormalDisk = 2, NormalMemory = 5;

    /// <summary>Brings this process up to what a program started by hand has. Never lowers anything.</summary>
    /// <returns>True when something was too low.</returns>
    public static bool RaiseToNormal()
    {
        var (cpu, disk, memory) = Read();
        bool slow = cpu is ProcessPriorityClass.BelowNormal or ProcessPriorityClass.Idle;
        if (!slow && disk >= NormalDisk && memory >= NormalMemory) return false;
        Set(slow ? ProcessPriorityClass.Normal : cpu, Math.Max(disk, NormalDisk), Math.Max(memory, NormalMemory));
        return true;
    }

    internal static (ProcessPriorityClass Cpu, int Disk, int Memory) Read()
    {
        using var me = Process.GetCurrentProcess();
        return NtQueryInformationProcess(me.Handle, ProcessIoPriority, out int disk, sizeof(int), 0) == 0
            && GetProcessInformation(me.Handle, ProcessMemoryPriority, out int memory, sizeof(int))
            ? (me.PriorityClass, disk, memory)
            : (me.PriorityClass, NormalDisk, NormalMemory); // unknown counts as fine: nothing to repair
    }

    internal static void Set(ProcessPriorityClass cpu, int disk, int memory)
    {
        using var me = Process.GetCurrentProcess();
        me.PriorityClass = cpu;
        _ = NtSetInformationProcess(me.Handle, ProcessIoPriority, disk, sizeof(int));
        SetProcessInformation(me.Handle, ProcessMemoryPriority, memory, sizeof(int));
    }

    private const int ProcessIoPriority = 33, ProcessMemoryPriority = 0;

    [DllImport("ntdll.dll")] private static extern int NtQueryInformationProcess(nint process, int what, out int value, int size, nint returned);
    [DllImport("ntdll.dll")] private static extern int NtSetInformationProcess(nint process, int what, in int value, int size);
    [DllImport("kernel32.dll")] private static extern bool GetProcessInformation(nint process, int what, out int value, int size);
    [DllImport("kernel32.dll")] private static extern bool SetProcessInformation(nint process, int what, in int value, int size);
}
