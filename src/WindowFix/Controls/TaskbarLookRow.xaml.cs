using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Media;
using WindowFix.Core.Model;

namespace WindowFix.Controls;

/// <summary>One situation in <see cref="TaskbarCard"/>: its name, its look in a few words and, except for the desktop, a switch.</summary>
public partial class TaskbarLookRow : UserControl
{
    private bool _refreshing;

    public TaskbarLookRow(TaskbarState state, string title)
    {
        State = state;
        InitializeComponent();
        TitleText.Text = title;
        AutomationProperties.SetName(EnabledSwitch, title + " 켜기");
        // the desktop look always counts; hidden instead of removed, so the summaries line up
        if (state == TaskbarState.Desktop) EnabledSwitch.Visibility = Visibility.Hidden;
    }

    public TaskbarState State { get; }

    /// <summary>The user folded or unfolded the row.</summary>
    public event Action<bool>? OpenChanged;

    /// <summary>The user used the switch.</summary>
    public event Action<bool>? EnabledChanged;

    public void Refresh(TaskbarLook look)
    {
        bool counts = State == TaskbarState.Desktop || look.Enabled;
        _refreshing = true;
        EnabledSwitch.IsChecked = look.Enabled;
        _refreshing = false;
        Texts.Opacity = counts ? 1 : 0.55;
        int strength = TaskbarLookEditor.StrengthOf(look.Argb);
        bool hasStrength = TaskbarLookEditor.HasStrength(look.Style);
        SummaryText.Text = TaskbarLookEditor.NameOf(look.Style) + (hasStrength ? $" {strength}%" : "");
        AutomationProperties.SetName(Header, $"{TitleText.Text}, {SummaryText.Text}");
        // the colour only where it can be seen
        Dot.Visibility = look.Style == TaskbarStyle.Opaque || hasStrength && strength > 0 ? Visibility.Visible : Visibility.Collapsed;
        Dot.Background = new SolidColorBrush(ColorPicker.ToColor(look.Argb));
    }

    public void Open(UIElement body)
    {
        Body.Child = body;
        SetOpen(true);
    }

    public void Close()
    {
        Body.Child = null;
        SetOpen(false);
    }

    private void SetOpen(bool open)
    {
        _refreshing = true;
        Header.IsChecked = open;
        _refreshing = false;
        Body.Visibility = open ? Visibility.Visible : Visibility.Collapsed;
        if (open) Box.SetResourceReference(Border.BorderBrushProperty, "Border.Subtle");
        else Box.BorderBrush = Brushes.Transparent;
    }

    private void OnHeaderToggled(object sender, RoutedEventArgs e)
    {
        if (!_refreshing) OpenChanged?.Invoke(Header.IsChecked == true);
    }

    private void OnEnabledToggled(object sender, RoutedEventArgs e)
    {
        if (!_refreshing) EnabledChanged?.Invoke(EnabledSwitch.IsChecked == true);
    }
}
