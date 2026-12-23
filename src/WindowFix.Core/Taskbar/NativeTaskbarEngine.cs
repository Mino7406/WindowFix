using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;
using static WindowFix.Core.Platform.NativeMethods;

namespace WindowFix.Core.Taskbar;

/// <summary>
/// The real <see cref="ITaskbarEngine"/>. The DLL is extracted and loaded on the first <see cref="Attach"/>, so nothing
/// happens for people who never switch the feature on. It stays loaded until WindowFix ends.
/// Not thread-safe: <see cref="TaskbarController"/> makes one call at a time.
/// </summary>
internal sealed unsafe class NativeTaskbarEngine(Func<Stream?> openDll, string baseDir) : ITaskbarEngine
{
    internal const uint ApiVersion = 2; // WF_TASKBAR_API_VERSION
    private const int E_FAIL = unchecked((int)0x80004005);
    private const int NotReady = unchecked((int)0x80070015); // HRESULT_FROM_WIN32(ERROR_NOT_READY)

    /// <summary>WfTaskbarAppearance in wf_taskbar.h.</summary>
    [StructLayout(LayoutKind.Sequential)]
    internal struct NativeAppearance
    {
        public uint Size, Style, TintArgb, HideTopLine;
    }

    /// <summary>A DLL that lacks one of these throws EntryPointNotFoundException here, before Explorer is touched.</summary>
    private sealed class Exports(nint module)
    {
        public readonly delegate* unmanaged[Stdcall]<uint*, int> GetVersion =
            (delegate* unmanaged[Stdcall]<uint*, int>)NativeLibrary.GetExport(module, "WfTaskbar_GetVersion");
        public readonly delegate* unmanaged[Stdcall]<nint, uint, uint, int> Attach =
            (delegate* unmanaged[Stdcall]<nint, uint, uint, int>)NativeLibrary.GetExport(module, "WfTaskbar_Attach");
        public readonly delegate* unmanaged[Stdcall]<NativeAppearance*, int> Apply =
            (delegate* unmanaged[Stdcall]<NativeAppearance*, int>)NativeLibrary.GetExport(module, "WfTaskbar_Apply");
        public readonly delegate* unmanaged[Stdcall]<nint, NativeAppearance*, int> ApplyTo =
            (delegate* unmanaged[Stdcall]<nint, NativeAppearance*, int>)NativeLibrary.GetExport(module, "WfTaskbar_ApplyTo");
        public readonly delegate* unmanaged[Stdcall]<int> Restore =
            (delegate* unmanaged[Stdcall]<int>)NativeLibrary.GetExport(module, "WfTaskbar_Restore");
    }

    private Exports? _dll;
    private FileStream? _file; // kept open: the DLL Explorer loads stays the one that was checked

    /// <summary>%LOCALAPPDATA%\WindowFix\native, with the DLL built into this assembly (absent in builds without it).</summary>
    public NativeTaskbarEngine() : this(
        () => typeof(NativeTaskbarEngine).Assembly.GetManifestResourceStream(NativeTaskbarLibrary.FileName),
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "WindowFix", "native"))
    { }

    public bool IsSupported { get; } = OperatingSystem.IsWindowsVersionAtLeast(10, 0, 22621)
        && RuntimeInformation.OSArchitecture == Architecture.X64 && RuntimeInformation.ProcessArchitecture == Architecture.X64;

    public bool IsOtherToolRunning()
    {
        var found = Process.GetProcessesByName("TranslucentTB");
        foreach (var p in found) p.Dispose();
        return found.Length > 0;
    }

    public nint FindTaskbar()
    {
        // Other shells and tools create windows of this class too.
        nint h = 0;
        while ((h = FindWindowEx(0, h, "Shell_TrayWnd", null)) != 0)
        {
            if (IsExplorerWindow(h)) return h;
        }
        return 0;
    }

    public int Attach(nint taskbar, int hostPid, int timeoutMs)
    {
        if (_dll is null)
        {
            int hr = Load();
            if (hr < 0) return hr;
        }
        return _dll!.Attach(taskbar, (uint)hostPid, (uint)timeoutMs);
    }

    public int Apply(TaskbarAppearance appearance)
    {
        if (_dll is null) return NotReady;
        var native = ToNative(appearance);
        return _dll.Apply(&native);
    }

    public int ApplyTo(nint taskbar, TaskbarAppearance appearance)
    {
        if (_dll is null) return NotReady;
        var native = ToNative(appearance);
        return _dll.ApplyTo(taskbar, &native);
    }

    public int Restore() => _dll is null ? NotReady : _dll.Restore();

    internal static NativeAppearance ToNative(TaskbarAppearance a) => new()
    {
        Size = (uint)sizeof(NativeAppearance),
        Style = (uint)a.Effect,
        TintArgb = a.TintArgb,
        HideTopLine = a.HideTopLine ? 1u : 0u,
    };

    /// <summary>Throws when the file can't be written, was swapped, or is not a DLL Windows can load.</summary>
    private int Load()
    {
        using var builtIn = openDll();
        if (builtIn is null) return E_FAIL;

        _file ??= NativeTaskbarLibrary.OpenVerified(builtIn, baseDir);
        var dll = new Exports(NativeTaskbarLibrary.Load(_file));
        uint version = 0;
        int hr = dll.GetVersion(&version);
        if (hr < 0) return hr;
        if (version != ApiVersion) return E_FAIL; // built from another header than this code
        _dll = dll;
        return 0;
    }

    private static bool IsExplorerWindow(nint hwnd)
    {
        if (GetWindowThreadProcessId(hwnd, out var pid) == 0) return false;
        var process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid);
        if (process == 0) return false;
        try
        {
            var sb = new StringBuilder(1024);
            uint size = (uint)sb.Capacity;
            return QueryFullProcessImageName(process, 0, sb, ref size)
                && Path.GetFileName(sb.ToString()).Equals("explorer.exe", StringComparison.OrdinalIgnoreCase);
        }
        finally
        {
            CloseHandle(process);
        }
    }

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern nint FindWindowEx(nint parent, nint after, string className, string? windowName);
}
