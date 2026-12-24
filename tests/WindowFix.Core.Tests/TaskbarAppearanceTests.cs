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

    [Theory]
    [InlineData(TaskbarStyle.Normal, 0x00000000u, GlassLoss.None)]
    [InlineData(TaskbarStyle.Opaque, 0x00102030u, GlassLoss.None)]
    [InlineData(TaskbarStyle.Clear, 0x00000000u, GlassLoss.None)]
    [InlineData(TaskbarStyle.Clear, 0x40102030u, GlassLoss.None)]
    [InlineData(TaskbarStyle.Blur, 0x00102030u, GlassLoss.Invisible)] // looks exactly like "Clear" at 0%
    [InlineData(TaskbarStyle.Blur, 0x01102030u, GlassLoss.PlainColor)]
    [InlineData(TaskbarStyle.Acrylic, 0x00102030u, GlassLoss.Invisible)]
    [InlineData(TaskbarStyle.Acrylic, 0xFF102030u, GlassLoss.PlainColor)]
    public void LossOf_TellsWhatIsLeftOfGlassWithoutTransparencyEffects(TaskbarStyle style, uint argb, GlassLoss withoutEffects)
    {
        var look = new TaskbarLook { Style = style, Argb = argb };

        Assert.Equal(withoutEffects, TaskbarTheme.LossOf(look, transparencyEnabled: false));
        Assert.Equal(GlassLoss.None, TaskbarTheme.LossOf(look, transparencyEnabled: true));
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
