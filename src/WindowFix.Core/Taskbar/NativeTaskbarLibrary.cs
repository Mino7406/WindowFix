using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using Microsoft.Win32.SafeHandles;

namespace WindowFix.Core.Taskbar;

/// <summary>
/// Puts the built-in DLL on disk and loads it. The folder is writable without admin rights while WindowFix may run as
/// admin, so a file found there is never trusted: its whole SHA-256 is checked right before every load.
/// </summary>
internal static class NativeTaskbarLibrary
{
    public const string FileName = "WindowFixTaskbar.dll";

    /// <summary>
    /// Returns &lt;baseDir&gt;\&lt;first 16 hex digits of the SHA-256&gt;\WindowFixTaskbar.dll, writing it when it is missing or
    /// differs. Throws when a wrong file can't be replaced (e.g. Explorer has it loaded).
    /// </summary>
    public static string EnsureExtracted(Stream dll, string baseDir)
    {
        var bytes = ReadAll(dll);
        return EnsureExtracted(bytes, SHA256.HashData(bytes), baseDir);
    }

    /// <summary>
    /// Extracts the DLL and returns it opened so that nobody can change, replace or move it until the stream is closed.
    /// The hash is checked on this open file, which leaves no gap between checking and <see cref="Load"/>.
    /// </summary>
    public static FileStream OpenVerified(Stream dll, string baseDir)
    {
        var bytes = ReadAll(dll);
        var hash = SHA256.HashData(bytes);
        var file = OpenLocked(EnsureExtracted(bytes, hash, baseDir));
        if (HasHash(file, hash)) return file;
        file.Dispose();
        throw new InvalidDataException($"{FileName} changed while it was being opened.");
    }

    /// <summary>
    /// Loads the file behind <paramref name="verified"/> (from <see cref="OpenVerified"/>, still open). Uses the real path of
    /// the open file, so a redirected folder can't lead elsewhere, and takes the DLL's own imports from System32 only.
    /// </summary>
    public static nint Load(FileStream verified)
    {
        nint module = LoadLibraryEx(FinalPath(verified.SafeFileHandle), 0, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return module != 0 ? module : throw new Win32Exception(Marshal.GetLastPInvokeError());
    }

    private static string EnsureExtracted(byte[] bytes, byte[] hash, string baseDir)
    {
        var dir = Path.Combine(baseDir, Convert.ToHexStringLower(hash)[..16]);
        var path = Path.Combine(dir, FileName);
        if (FileHasHash(path, hash)) return path;

        Directory.CreateDirectory(dir);
        var temp = Path.Combine(dir, $"{Guid.NewGuid():N}.tmp");
        try
        {
            File.WriteAllBytes(temp, bytes);
            File.Move(temp, path, overwrite: true);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException && FileHasHash(path, hash))
        {
            // Another WindowFix (restarting as admin) wrote the same file first.
        }
        finally
        {
            try { File.Delete(temp); } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { }
        }
        return path;
    }

    private static byte[] ReadAll(Stream s)
    {
        using var copy = new MemoryStream();
        s.CopyTo(copy);
        return copy.ToArray();
    }

    private static bool FileHasHash(string path, byte[] hash)
    {
        if (!File.Exists(path)) return false;
        using var file = OpenLocked(path);
        return HasHash(file, hash);
    }

    /// <summary>FileShare.Read: others may read or load the file, but not write, rename or delete it.</summary>
    private static FileStream OpenLocked(string path) => new(path, FileMode.Open, FileAccess.Read, FileShare.Read);

    private static bool HasHash(FileStream file, byte[] hash) => SHA256.HashData(file).AsSpan().SequenceEqual(hash);

    private static string FinalPath(SafeFileHandle file)
    {
        var sb = new StringBuilder(1024);
        uint n = GetFinalPathNameByHandle(file, sb, (uint)sb.Capacity, 0);
        if (n == 0) throw new Win32Exception(Marshal.GetLastPInvokeError());
        if (n >= sb.Capacity) throw new PathTooLongException();
        var path = sb.ToString();
        // \\?\C:\… → C:\…: Explorer gets this path too, and plain paths work everywhere.
        return path.StartsWith(@"\\?\", StringComparison.Ordinal) && path[5] == ':' ? path[4..] : path;
    }

    private const uint LOAD_LIBRARY_SEARCH_SYSTEM32 = 0x00000800;

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern nint LoadLibraryEx(string path, nint reserved, uint flags);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern uint GetFinalPathNameByHandle(SafeFileHandle file, StringBuilder path, uint capacity, uint flags);
}
