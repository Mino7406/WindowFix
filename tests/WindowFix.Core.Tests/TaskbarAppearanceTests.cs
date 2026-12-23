using WindowFix.Core.Model;
using WindowFix.Core.Taskbar;

namespace WindowFix.Core.Tests;

public sealed class TaskbarAppearanceTests
{
    [Theory]
    [InlineData(0, false, 0x00000000u)]
    [InlineData(0, true, 0x00FFFFFFu)]
    [InlineData(50, false, 0x80000000u)]
    [InlineData(100, true, 0xFFFFFFFFu)]
    [InlineData(-5, false, 0x00000000u)]  // hand-edited config
    [InlineData(500, false, 0xFF000000u)]
    public void From_TintFollowsTaskbarThemeAndStrength(int strength, bool light, uint expected)
    {
        var a = TaskbarAppearance.From(new AppSettings { TaskbarStrength = strength }, light);

        Assert.Equal(expected, a.TintArgb);
    }

    [Fact]
    public void From_CopiesStyleAndTopLine()
    {
        var a = TaskbarAppearance.From(new AppSettings { TaskbarStyle = TaskbarStyle.Glass, TaskbarHideTopLine = false }, false);

        Assert.Equal(TaskbarStyle.Glass, a.Style);
        Assert.False(a.HideTopLine);
    }
}
