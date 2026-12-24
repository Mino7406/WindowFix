using System.Security;
using Microsoft.Win32;
using WindowFix.Core.Model;

namespace WindowFix.Core.Taskbar;

/// <summary>What the user misses of a look because Windows' transparency effects are off.</summary>
public enum GlassLoss
{
    None,
    /// <summary>Nothing is blurred; the look is a plain colour.</summary>
    PlainColor,
    /// <summary>Nothing is blurred and the colour is at 0%, so it looks exactly like <see cref="TaskbarStyle.Clear"/>.</summary>
    Invisible,
}

/// <summary>Windows settings that decide how the transparent taskbar looks. A missing value means the Windows default: on.</summary>
public static class TaskbarTheme
{
    /// <summary>Theme of the taskbar ("Windows 모드"), which can differ from the app theme.</summary>
    public static bool IsLight() => Read("SystemUsesLightTheme");

    /// <summary>"투명 효과". When off, Windows shows glass as a plain colour.</summary>
    public static bool TransparencyEnabled() => Read("EnableTransparency");

    /// <summary>Only these are drawn as glass; Windows does that only while its transparency effects are on.</summary>
    public static bool IsGlass(TaskbarStyle style) => style is TaskbarStyle.Blur or TaskbarStyle.Acrylic;

    public static GlassLoss LossOf(TaskbarLook look, bool transparencyEnabled)
    {
        if (transparencyEnabled || !IsGlass(look.Style)) return GlassLoss.None;
        return look.Argb >> 24 == 0 ? GlassLoss.Invisible : GlassLoss.PlainColor;
    }

    private static bool Read(string name)
    {
        try
        {
            using var key = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize");
            return IsOn(key?.GetValue(name));
        }
        catch (Exception ex) when (ex is SecurityException or UnauthorizedAccessException or IOException)
        {
            return true;
        }
    }

    internal static bool IsOn(object? registryValue) => registryValue is not 0;
}
