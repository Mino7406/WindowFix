using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;
using WindowFix.Core.Model;
using WindowFix.Core.Taskbar;

namespace WindowFix.Core.Tests;

public sealed class NativeTaskbarLibraryTests : IDisposable
{
    private readonly string _dir = Directory.CreateTempSubdirectory("wf-taskbar-").FullName;

    public void Dispose() => Directory.Delete(_dir, recursive: true);

    private static MemoryStream Dll(string content = "abc") => new(Encoding.ASCII.GetBytes(content));

    // SHA-256("abc") = ba7816bf8f01cfea414140de5dae2223…
    private string AbcPath => Path.Combine(_dir, "ba7816bf8f01cfea", "WindowFixTaskbar.dll");

    [Fact]
    public void Extract_WritesFile()
    {
        var path = NativeTaskbarLibrary.EnsureExtracted(Dll(), _dir);

        Assert.Equal(AbcPath, path);
        Assert.Equal("abc", File.ReadAllText(path));
        Assert.Single(Directory.GetFiles(Path.GetDirectoryName(path)!)); // no temp file left
    }

    [Fact]
    public void Extract_Again_ReusesFile()
    {
        NativeTaskbarLibrary.EnsureExtracted(Dll(), _dir);
        var old = new DateTime(2020, 1, 1, 0, 0, 0, DateTimeKind.Utc);
        File.SetLastWriteTimeUtc(AbcPath, old);

        var path = NativeTaskbarLibrary.EnsureExtracted(Dll(), _dir);

        Assert.Equal(AbcPath, path);
        Assert.Equal(old, File.GetLastWriteTimeUtc(path));
    }

    [Theory]
    [InlineData("abX")] // same length
    [InlineData("ab")]  // cut short
    [InlineData("")]
    public void Extract_TamperedFile_IsReplaced(string content)
    {
        NativeTaskbarLibrary.EnsureExtracted(Dll(), _dir);
        File.WriteAllText(AbcPath, content);

        var path = NativeTaskbarLibrary.EnsureExtracted(Dll(), _dir);

        Assert.Equal("abc", File.ReadAllText(path));
    }

    [Fact]
    public void Extract_TamperedFileInUse_Throws()
    {
        NativeTaskbarLibrary.EnsureExtracted(Dll(), _dir);
        File.WriteAllText(AbcPath, "abX");
        using var explorer = new FileStream(AbcPath, FileMode.Open, FileAccess.Read, FileShare.Read);

        var ex = Record.Exception(() => NativeTaskbarLibrary.EnsureExtracted(Dll(), _dir));

        Assert.True(ex is IOException or UnauthorizedAccessException, $"got {ex}");
        Assert.Single(Directory.GetFiles(Path.GetDirectoryName(AbcPath)!));
    }

    [Fact]
    public void OpenVerified_FileCannotBeSwappedWhileOpen()
    {
        // Between checking the hash and loading, nobody may put another DLL in its place (WindowFix may run as admin).
        using var file = NativeTaskbarLibrary.OpenVerified(Dll(), _dir);
        var other = Path.Combine(_dir, "evil.dll");
        File.WriteAllText(other, "evil");

        Assert.ThrowsAny<Exception>(() => File.WriteAllText(AbcPath, "evil"));
        Assert.ThrowsAny<Exception>(() => File.Move(other, AbcPath, overwrite: true));
        Assert.ThrowsAny<Exception>(() => File.Move(AbcPath, AbcPath + ".old"));
        Assert.ThrowsAny<Exception>(() => Directory.Move(Path.GetDirectoryName(AbcPath)!, Path.Combine(_dir, "moved")));
        Assert.Equal("abc", File.ReadAllText(AbcPath));
    }

    [Fact]
    public void Load_LoadsTheExtractedFile()
    {
        // Any real DLL will do; version.dll is small and has no side effects.
        using var dll = File.OpenRead(Path.Combine(Environment.SystemDirectory, "version.dll"));
        using var file = NativeTaskbarLibrary.OpenVerified(dll, _dir);

        var module = NativeTaskbarLibrary.Load(file);
        try
        {
            Assert.True(NativeLibrary.TryGetExport(module, "GetFileVersionInfoSizeW", out _));
        }
        finally
        {
            NativeLibrary.Free(module);
        }
    }

    [Fact]
    public void Load_FolderRedirectedAfterCheck_StillLoadsTheCheckedFile()
    {
        // A junction can be pointed elsewhere without admin rights, even while a file behind it is open.
        var good = Directory.CreateDirectory(Path.Combine(_dir, "good")).FullName;
        var evil = Directory.CreateDirectory(Path.Combine(_dir, "evil")).FullName;
        var link = Path.Combine(_dir, "link");
        MakeJunction(link, good);
        using var dll = File.OpenRead(Path.Combine(Environment.SystemDirectory, "version.dll"));
        using var file = NativeTaskbarLibrary.OpenVerified(dll, link);
        var inEvil = Path.Combine(evil, Path.GetRelativePath(link, file.Name));
        Directory.CreateDirectory(Path.GetDirectoryName(inEvil)!);
        File.WriteAllText(inEvil, "evil");
        Directory.Delete(link); // removes only the junction
        MakeJunction(link, evil);
        Assert.Equal("evil", File.ReadAllText(file.Name));

        var module = NativeTaskbarLibrary.Load(file);

        Assert.True(NativeLibrary.TryGetExport(module, "GetFileVersionInfoSizeW", out _));
        NativeLibrary.Free(module);
        Directory.Delete(link);
    }

    private static void MakeJunction(string link, string target)
    {
        var start = new ProcessStartInfo("cmd.exe", ["/c", "mklink", "/J", link, target]) { CreateNoWindow = true, RedirectStandardOutput = true };
        using var p = Process.Start(start)!;
        p.WaitForExit();
        Assert.Equal(0, p.ExitCode);
    }

    [Fact]
    public void Load_NotADll_Throws()
    {
        using var file = NativeTaskbarLibrary.OpenVerified(Dll(), _dir);

        Assert.ThrowsAny<Exception>(() => NativeTaskbarLibrary.Load(file));
    }

    // ---- engine, without the real DLL ----

    [Fact]
    public void Engine_DllNotBuiltIn_ReturnsFailure()
    {
        var engine = new NativeTaskbarEngine(() => null, _dir);

        Assert.Equal(unchecked((int)0x80004005), engine.Attach(1, 1, 1000));
        Assert.True(engine.Apply(new TaskbarAppearance(TaskbarEffect.Color, 0, true)) < 0);
        Assert.True(engine.Restore() < 0);
        Assert.Empty(Directory.GetFileSystemEntries(_dir));
    }

    [Fact]
    public void Engine_ApplyOrRestoreBeforeAttach_DoesNotLoadAnything()
    {
        bool opened = false;
        var engine = new NativeTaskbarEngine(() => { opened = true; return Dll(); }, _dir);

        Assert.True(engine.Apply(new TaskbarAppearance(TaskbarEffect.Color, 0, true)) < 0);
        Assert.True(engine.Restore() < 0);
        Assert.False(opened);
    }

    [Fact]
    public void Engine_AppearanceMatchesTheHeader()
    {
        var a = NativeTaskbarEngine.ToNative(new TaskbarAppearance(TaskbarEffect.Acrylic, 0x80FFFFFF, true));

        Assert.Equal(16, Marshal.SizeOf(a));
        Assert.Equal(16u, a.Size);
        Assert.Equal(1u, a.Style);
        Assert.Equal(0x80FFFFFFu, a.TintArgb);
        Assert.Equal(1u, a.HideTopLine);
        Assert.Equal(0u, NativeTaskbarEngine.ToNative(new TaskbarAppearance(TaskbarEffect.Color, 0, false)).Style);
        Assert.Equal(0u, NativeTaskbarEngine.ToNative(new TaskbarAppearance(TaskbarEffect.Color, 0, false)).HideTopLine);
    }

    [Theory]
    [InlineData(null, true)] // value missing
    [InlineData(1, true)]
    [InlineData(0, false)]
    [InlineData("0", true)] // wrong registry type counts as missing
    public void Theme_ReadsRegistryFlag(object? value, bool expected) => Assert.Equal(expected, TaskbarTheme.IsOn(value));
}
