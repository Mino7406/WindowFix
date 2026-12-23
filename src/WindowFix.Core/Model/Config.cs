namespace WindowFix.Core.Model;

public sealed class WindowMatch
{
    public string ExeName { get; set; } = "";
    public string? TitleContains { get; set; }
    public string? ClassName { get; set; }

    /// <summary>Title when the layout was saved; a tie-break hint, never a requirement.</summary>
    public string? SavedTitle { get; set; }
}

public sealed class MonitorRef
{
    public string DevicePath { get; set; } = "";
    public bool IsPrimary { get; set; }
    public int Width { get; set; }
    public int Height { get; set; }
}

public sealed class WindowEntry
{
    public Guid Id { get; set; } = Guid.NewGuid();
    public WindowMatch Match { get; set; } = new();
    public MonitorRef Monitor { get; set; } = new();
    public RelRect Rect { get; set; }
    public bool Maximized { get; set; }
    public bool LaunchIfMissing { get; set; }
    public string? LaunchPath { get; set; }
    public string? LaunchArgs { get; set; }
    public string DisplayName { get; set; } = "";

    /// <summary>While locked, a minimize is undone (window stays visible).</summary>
    public bool NoMinimize { get; set; }

    /// <summary>Keep this window above normal windows.</summary>
    public bool AlwaysOnTop { get; set; }

    /// <summary>While locked, start the app again if it closes or crashes (rate-limited).</summary>
    public bool RelaunchIfClosed { get; set; }
}

public sealed class Preset
{
    public Guid Id { get; set; } = Guid.NewGuid();
    public string Name { get; set; } = "";
    public List<WindowEntry> Windows { get; set; } = [];
}

[System.Text.Json.Serialization.JsonConverter(typeof(System.Text.Json.Serialization.JsonStringEnumConverter<ThemeMode>))]
public enum ThemeMode { System, Light, Dark }

public static class ThemeResolver
{
    /// <summary>Whether to show the dark theme; <paramref name="systemDark"/> is Windows' app mode.</summary>
    public static bool IsDark(ThemeMode mode, bool systemDark) => mode switch
    {
        ThemeMode.Dark => true,
        ThemeMode.Light => false,
        _ => systemDark,
    };
}

[System.Text.Json.Serialization.JsonConverter(typeof(TaskbarStyleConverter))]
public enum TaskbarStyle
{
    /// <summary>Windows' own background.</summary>
    Normal,
    Opaque, Clear, Blur, Acrylic,
}

/// <summary>
/// By name. A style this version doesn't know (saved by a later one) becomes the default: an error would make the whole
/// config count as corrupt and lose the user's layouts.
/// </summary>
internal sealed class TaskbarStyleConverter : System.Text.Json.Serialization.JsonConverter<TaskbarStyle>
{
    public override bool HandleNull => true;

    public override TaskbarStyle Read(ref System.Text.Json.Utf8JsonReader reader, Type type, System.Text.Json.JsonSerializerOptions options)
    {
        if (reader.TokenType == System.Text.Json.JsonTokenType.String &&
            Enum.TryParse<TaskbarStyle>(reader.GetString(), ignoreCase: true, out var style) && Enum.IsDefined(style)) return style;
        reader.Skip();
        return new TaskbarLook().Style;
    }

    public override void Write(System.Text.Json.Utf8JsonWriter writer, TaskbarStyle value, System.Text.Json.JsonSerializerOptions options) =>
        writer.WriteStringValue(value.ToString());
}

/// <summary>Situations with their own taskbar look. <see cref="Desktop"/> is the base when none of the others applies.</summary>
public enum TaskbarState { Desktop, VisibleWindow, MaximizedWindow, StartOpened, SearchOpened, TaskViewOpened, BatterySaver }

public sealed record TaskbarLook
{
    /// <summary>Whether this situation changes the taskbar. Ignored for the desktop.</summary>
    public bool Enabled { get; set; }
    public TaskbarStyle Style { get; set; } = TaskbarStyle.Clear;
    /// <summary>0xAARRGGBB. Unused by <see cref="TaskbarStyle.Normal"/>; <see cref="TaskbarStyle.Opaque"/> ignores the alpha.</summary>
    public uint Argb { get; set; }
    /// <summary>The thin line Windows draws along the top edge.</summary>
    public bool ShowTopLine { get; set; }
}

/// <summary>Defaults follow TranslucentTB on Windows 11: see-through, and Windows' own look in task view.</summary>
public sealed record TaskbarLooks
{
    public TaskbarLook Desktop { get; set; } = new();
    public TaskbarLook VisibleWindow { get; set; } = new();
    public TaskbarLook MaximizedWindow { get; set; } = new() { Style = TaskbarStyle.Acrylic, ShowTopLine = true };
    public TaskbarLook StartOpened { get; set; } = new() { Style = TaskbarStyle.Normal, ShowTopLine = true };
    public TaskbarLook SearchOpened { get; set; } = new() { Style = TaskbarStyle.Normal, ShowTopLine = true };
    public TaskbarLook TaskViewOpened { get; set; } = new() { Enabled = true, Style = TaskbarStyle.Normal, ShowTopLine = true };
    public TaskbarLook BatterySaver { get; set; } = new() { Style = TaskbarStyle.Opaque };

    public TaskbarLook For(TaskbarState state) => state switch
    {
        TaskbarState.VisibleWindow => VisibleWindow,
        TaskbarState.MaximizedWindow => MaximizedWindow,
        TaskbarState.StartOpened => StartOpened,
        TaskbarState.SearchOpened => SearchOpened,
        TaskbarState.TaskViewOpened => TaskViewOpened,
        TaskbarState.BatterySaver => BatterySaver,
        _ => Desktop,
    };

    /// <summary>Independent copy, so a background worker never sees the settings change under it.</summary>
    public TaskbarLooks Copy() => new()
    {
        Desktop = Desktop with { },
        VisibleWindow = VisibleWindow with { },
        MaximizedWindow = MaximizedWindow with { },
        StartOpened = StartOpened with { },
        SearchOpened = SearchOpened with { },
        TaskViewOpened = TaskViewOpened with { },
        BatterySaver = BatterySaver with { },
    };
}

public sealed class AppSettings
{
    public ThemeMode Theme { get; set; } = ThemeMode.System;

    /// <summary>Run WindowFix elevated (needed to move windows of admin apps such as some games); boot via a scheduled task.</summary>
    public bool AlwaysAdmin { get; set; }

    /// <summary>Look for a new GitHub release at start and once a day.</summary>
    public bool AutoUpdateCheck { get; set; } = true;

    /// <summary>"Windows 알림 받기": tray notifications (boot restore result, new version). Name kept for saved configs.</summary>
    public bool BootNotify { get; set; } = true;
    public DateTime? LastUpdateCheckUtc { get; set; }
    /// <summary>Release tag the user chose to skip ("이 버전 건너뛰기").</summary>
    public string? SkippedUpdateTag { get; set; }
    public bool LockEnabled { get; set; }
    public Guid? CurrentPresetId { get; set; }
    public Guid? StartupPresetId { get; set; }
    public bool ShowTrayIcon { get; set; }
    public bool ShowLockButton { get; set; } = true;
    public int? LockButtonX { get; set; }
    public int? LockButtonY { get; set; }

    /// <summary>"투명 작업표시줄 켜기". Keeps WindowFix running in the background, like the lock does.</summary>
    public bool TaskbarEnabled { get; set; }
    public TaskbarLooks TaskbarLooks { get; set; } = new();
    /// <summary>
    /// It switched itself off because it did not work. Saved, because WindowFix may end right then, before anyone saw why.
    /// </summary>
    public bool TaskbarFailed { get; set; }

    /// <summary>The user's choice; it also ends the message about the last failure.</summary>
    public void SwitchTaskbar(bool on) => (TaskbarEnabled, TaskbarFailed) = (on, false);

    public void TaskbarGaveUp() => (TaskbarEnabled, TaskbarFailed) = (false, true);
}

public sealed class AppConfig
{
    public int Version { get; set; } = 1;
    public List<Preset> Presets { get; set; } = [];
    public AppSettings Settings { get; set; } = new();
}
