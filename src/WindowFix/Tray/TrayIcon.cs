using System.Runtime.CompilerServices;
using System.Windows;
using WindowFix.Core.Lock;
using Forms = System.Windows.Forms;

namespace WindowFix.Tray;

/// <summary>
/// The app's tray icon, off by default. The real one (<see cref="FormsTrayIcon"/>) is made the first time it has to be
/// seen: just creating it loads Windows Forms, over 20 MB of memory for an icon most people never turn on.
/// Nothing in this class may mention a Windows Forms type, or that load comes back.
/// </summary>
public sealed class TrayIcon(AppHost host) : IDisposable
{
    private FormsTrayIcon? _real;
    private LockState _state = LockState.Off;

    public bool Visible
    {
        set
        {
            if (value) Real().Visible = true;
            else if (_real is not null) _real.Visible = false;
        }
    }

    /// <summary>Notification bubble; clicking it opens the main window. Shows the icon for a moment when it is hidden.</summary>
    public void ShowBalloon(string title, string text) => Real().ShowBalloon(title, text);

    public void Update(LockState state)
    {
        _state = state;
        _real?.Update(state);
    }

    private FormsTrayIcon Real()
    {
        if (_real is null)
        {
            _real = new FormsTrayIcon(host);
            _real.Update(_state);
        }
        return _real;
    }

    public void Dispose() => _real?.Dispose();
}

/// <summary>Notification-area icon. Menu: open, apply a layout, lock on/off (or re-lock when paused), quit.</summary>
internal sealed class FormsTrayIcon : IDisposable
{
    private readonly AppHost _host;
    private readonly Forms.NotifyIcon _icon;

    // NoInlining on what TrayIcon calls: inlined there, it would load Windows Forms even when not reached.
    [MethodImpl(MethodImplOptions.NoInlining)]
    public FormsTrayIcon(AppHost host)
    {
        _host = host;
        using var stream = Application.GetResourceStream(new Uri("pack://application:,,,/Assets/WindowFix.ico")).Stream;
        _icon = new Forms.NotifyIcon
        {
            Icon = new System.Drawing.Icon(stream, Forms.SystemInformation.SmallIconSize),
            Text = "WindowFix",
            ContextMenuStrip = new Forms.ContextMenuStrip(),
        };
        _icon.ContextMenuStrip.Opening += (_, _) => BuildMenu();
        _icon.MouseClick += (_, e) => { if (e.Button == Forms.MouseButtons.Left) _host.ShowMainWindow(); };
        BuildMenu();
    }

    public bool Visible
    {
        [MethodImpl(MethodImplOptions.NoInlining)]
        set => _icon.Visible = value;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    public void ShowBalloon(string title, string text)
    {
        bool wasHidden = !_icon.Visible;
        if (wasHidden)
        {
            _icon.Visible = true; // a bubble needs an icon; put it back afterwards
            var hide = new System.Windows.Threading.DispatcherTimer { Interval = TimeSpan.FromSeconds(8) };
            hide.Tick += (_, _) => { hide.Stop(); _icon.Visible = _host.Config.Settings.ShowTrayIcon; };
            hide.Start();
        }
        _icon.BalloonTipClicked -= OnBalloonClicked;
        _icon.BalloonTipClicked += OnBalloonClicked;
        _icon.ShowBalloonTip(6000, title, text, Forms.ToolTipIcon.Info);
    }

    private void OnBalloonClicked(object? sender, EventArgs e) => _host.ShowMainWindow();

    [MethodImpl(MethodImplOptions.NoInlining)]
    public void Update(LockState state) =>
        _icon.Text = state switch
        {
            LockState.Active => "WindowFix · 창 고정 중",
            LockState.Paused => "WindowFix · 잠깐 풀어 둠",
            _ => "WindowFix",
        };

    private void BuildMenu()
    {
        var menu = _icon.ContextMenuStrip!;
        menu.Items.Clear();
        bool dark = ThemeManager.IsDark;
        menu.Renderer = new ThemedMenuRenderer(dark);
        menu.Font = new System.Drawing.Font("Segoe UI", 9.75f);
        menu.Padding = new Forms.Padding(2, 4, 2, 4);
        menu.ShowImageMargin = true;
        if (menu.IsHandleCreated) ThemedMenuRenderer.RoundCorners(menu); else menu.HandleCreated += (_, _) => ThemedMenuRenderer.RoundCorners(menu);
        var open = new Forms.ToolStripMenuItem("WindowFix 열기", null, (_, _) => _host.ShowMainWindow()) { Font = new System.Drawing.Font(menu.Font, System.Drawing.FontStyle.Bold) };
        menu.Items.Add(open);
        menu.Items.Add(new Forms.ToolStripMenuItem("WindowFix 설정", null, (_, _) => _host.ShowSettings()));
        menu.Items.Add(new Forms.ToolStripSeparator());

        var apply = new Forms.ToolStripMenuItem("이 배치로 맞추기");
        foreach (var p in _host.Config.Presets)
        {
            var id = p.Id;
            apply.DropDownItems.Add(new Forms.ToolStripMenuItem(p.Name, null, (_, _) => _host.ApplyPreset(id))
            {
                Checked = p.Id == _host.CurrentPreset?.Id,
            });
        }
        apply.Enabled = apply.DropDownItems.Count > 0;
        apply.DropDown.Renderer = menu.Renderer;
        apply.DropDown.Font = menu.Font;
        menu.Items.Add(apply);

        switch (_host.Lock.State)
        {
            case LockState.Paused:
                menu.Items.Add(new Forms.ToolStripMenuItem("다시 고정하기 (원래 자리로)", null, (_, _) => _host.Lock.TogglePause()));
                break;
            case LockState.Active:
                menu.Items.Add(new Forms.ToolStripMenuItem("잠깐 풀기", null, (_, _) => _host.Lock.TogglePause()));
                break;
        }
        menu.Items.Add(new Forms.ToolStripMenuItem("창 고정", null, (_, _) => _host.SetLockEnabled(!_host.Config.Settings.LockEnabled))
        {
            Checked = _host.Config.Settings.LockEnabled,
            Enabled = _host.Config.Presets.Count > 0,
        });

        menu.Items.Add(new Forms.ToolStripSeparator());
        menu.Items.Add(new Forms.ToolStripMenuItem("WindowFix 끝내기", null, (_, _) => _host.Shutdown()) { Tag = "danger" });
        if (_host.IsEditing) // while a layout is being edited only opening and quitting make sense
            foreach (Forms.ToolStripItem item in menu.Items)
                if (item is Forms.ToolStripMenuItem mi && mi.Text is not ("WindowFix 열기" or "WindowFix 끝내기")) mi.Enabled = false;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    public void Dispose()
    {
        _icon.Visible = false;
        _icon.Dispose();
    }
}
