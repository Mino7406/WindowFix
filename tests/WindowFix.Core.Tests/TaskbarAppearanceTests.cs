using WindowFix.Core.Model;
using WindowFix.Core.Taskbar;

namespace WindowFix.Core.Tests;

public sealed class TaskbarAppearanceTests
{
    [Theory]
    [InlineData(TaskbarStyle.Normal, TaskbarEffect.Original, 0u)]
    [InlineData(TaskbarStyle.Opaque, TaskbarEffect.Color, 0xFF102030u)]
    [InlineData(TaskbarStyle.Clear, TaskbarEffect.Color, 0x40102030u)]
    [InlineData(TaskbarStyle.Blur, TaskbarEffect.Blur, 0x40102030u)]
    [InlineData(TaskbarStyle.Acrylic, TaskbarEffect.Acrylic, 0x40102030u)]
    public void From_MapsStyleAndColour(TaskbarStyle style, TaskbarEffect effect, uint tint)
    {
        var a = TaskbarAppearance.From(new TaskbarLook { Style = style, Argb = 0x40102030, ShowTopLine = true });

        Assert.Equal(new TaskbarAppearance(effect, tint, HideTopLine: false), a);
    }

    [Fact]
    public void Looks_ForEveryState_AreSeparate_AndCopyIsIndependent()
    {
        var looks = new TaskbarLooks();
        var states = Enum.GetValues<TaskbarState>();
        for (int i = 0; i < states.Length; i++) looks.For(states[i]).Argb = (uint)i + 1;
        Assert.Equal(states.Select((_, i) => (uint)i + 1), states.Select(s => looks.For(s).Argb));

        var copy = looks.Copy();
        Assert.Equal(looks, copy);
        foreach (var s in states) looks.For(s).Argb = 99;
        Assert.All(states, s => Assert.NotEqual(99u, copy.For(s).Argb));
    }
}
