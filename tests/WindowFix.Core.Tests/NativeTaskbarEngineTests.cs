using System.Runtime.CompilerServices;
using System.Text.RegularExpressions;
using WindowFix.Core.Taskbar;

namespace WindowFix.Core.Tests;

public class NativeTaskbarEngineTests
{
    /// <summary>A DLL of another version is refused, so a forgotten number would switch the feature off for everyone.</summary>
    [Fact]
    public void ApiVersion_IsTheOneOfTheHeader()
    {
        var header = File.ReadAllText(Path.Combine(RepositoryRoot(), "native", "TaskbarTap", "include", "wf_taskbar.h"));

        var version = Regex.Match(header, @"#define\s+WF_TASKBAR_API_VERSION\s+(\d+)u").Groups[1].Value;

        Assert.Equal(version, NativeTaskbarEngine.ApiVersion.ToString());
    }

    private static string RepositoryRoot([CallerFilePath] string thisFile = "") =>
        Path.GetFullPath(Path.Combine(Path.GetDirectoryName(thisFile)!, "..", ".."));
}
