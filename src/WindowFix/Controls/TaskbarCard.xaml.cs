using System.Windows;
using System.Windows.Controls;
using System.Windows.Threading;
using WindowFix.Core.Model;

namespace WindowFix.Controls;

/// <summary>
/// Settings card "투명 작업표시줄 켜기": the switch, and once it is on one row per situation. At most one row is open;
/// it holds the only <see cref="TaskbarLookEditor"/>. While a row is open and WindowFix is the active window, its look
/// is previewed on the taskbar; switching to another window shows the real one, so a situation can be tried out.
/// </summary>
public partial class TaskbarCard : UserControl
{
    private static readonly (TaskbarState State, string Title)[] Situations =
    [
        (TaskbarState.Desktop, "바탕화면"),
        (TaskbarState.VisibleWindow, "창이 열려 있을 때"),
        (TaskbarState.MaximizedWindow, "창을 최대화했을 때"),
        (TaskbarState.StartOpened, "시작 메뉴를 열었을 때"),
        (TaskbarState.SearchOpened, "검색을 열었을 때"),
        (TaskbarState.TaskViewOpened, "작업 보기를 열었을 때"),
        (TaskbarState.BatterySaver, "배터리 절약 모드일 때"),
    ];

    private readonly TaskbarLookEditor _editor = new();
    private readonly List<TaskbarLookRow> _rows = [];
    private TaskbarFeature? _feature;
    private TaskbarState? _open;
    private Window? _window;
    private bool _windowActive;
    private bool _refreshing;

    public TaskbarCard()
    {
        InitializeComponent();
        foreach (var (state, title) in Situations)
        {
            var row = new TaskbarLookRow(state, title);
            row.OpenChanged += open => Open(open ? state : null);
            row.EnabledChanged += on => Edit(state, on);
            _rows.Add(row);
            (state == TaskbarState.Desktop ? DesktopRow : SituationRows).Children.Add(row);
        }
        _editor.Edited += Refresh;
        IsVisibleChanged += (_, _) =>
        {
            if (!IsVisible) Open(null); // left the settings page or closed the window
            UpdatePreview();
        };
        Loaded += (_, _) => WatchWindow();
    }

    /// <summary>Call once, before the first <see cref="Refresh"/>.</summary>
    public void Attach(TaskbarFeature feature)
    {
        _feature = feature;
        _editor.Feature = feature;
        feature.Changed += Refresh;
    }

    /// <summary>Shows the current settings.</summary>
    public void Refresh()
    {
        if (_feature is null) return;
        bool on = _feature.IsSupported && _feature.IsEnabled;
        _refreshing = true; // setting the switch below must not count as the user changing it
        Master.IsEnabled = _feature.IsSupported;
        Master.IsChecked = on;
        _refreshing = false;
        Options.Visibility = on ? Visibility.Visible : Visibility.Collapsed;
        if (!on) Open(null);
        foreach (var row in _rows) row.Refresh(_feature.Looks.For(row.State));
        if (_open is not null) _editor.Refresh();
        ShowNotice();
    }

    private void OnMasterToggled(object sender, RoutedEventArgs e)
    {
        if (_refreshing || _feature is null) return;
        bool on = Master.IsChecked == true;
        _feature.SetEnabled(on);
        Refresh();
        if (on) Open(TaskbarState.Desktop); // the one look to start with; the other situations stay folded
    }

    private void Edit(TaskbarState state, bool enabled)
    {
        _feature?.Edit(state, look => look.Enabled = enabled, save: true);
        Refresh();
    }

    private void Open(TaskbarState? state)
    {
        if (_open == state) return;
        _editor.Commit();
        _open = state;
        foreach (var row in _rows) row.Close(); // first, so the editor has left the old row
        if (state is { } s)
        {
            var row = _rows.First(r => r.State == s);
            _editor.Show(s);
            row.Open(_editor);
            // The row above may just have folded and moved this one: keep it on screen.
            Dispatcher.BeginInvoke(row.BringIntoView, DispatcherPriority.Loaded);
        }
        UpdatePreview();
        ShowNotice(); // depends on what is previewed
    }

    private void ShowNotice()
    {
        NoticeText.Text = _feature?.Notice ?? "";
        NoticeText.Visibility = NoticeText.Text.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
    }

    private void UpdatePreview() => _feature?.Preview(IsVisible && _windowActive ? _open : null);

    private void WatchWindow()
    {
        if (_window is not null || Window.GetWindow(this) is not { } window) return;
        _window = window;
        _windowActive = window.IsActive;
        window.Activated += (_, _) => { _windowActive = true; UpdatePreview(); };
        window.Deactivated += (_, _) => { _windowActive = false; UpdatePreview(); };
        UpdatePreview();
    }
}
