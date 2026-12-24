using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Media;
using WindowFix.Core.Model;
using WindowFix.Core.Taskbar;

namespace WindowFix.Controls;

/// <summary>
/// Look, colour, strength and top line of one situation. Every change goes to the taskbar at once; the settings are
/// saved when a drag ends (or a key was pressed, a button clicked), not on every step of it.
/// </summary>
public partial class TaskbarLookEditor : UserControl
{
    private TaskbarState _state;
    private bool _refreshing;
    private bool _dragging;
    private bool _unsaved;

    public TaskbarLookEditor()
    {
        InitializeComponent();
        foreach (RadioButton b in Styles.Children) b.Content = NameOf((TaskbarStyle)b.Tag);
        Picker.Picked += () => Edit(look => look.Argb = (look.Argb & 0xFF000000u) | Picker.Rgb, save: false);
        Picker.Done += Commit;
    }

    public TaskbarFeature? Feature { get; set; }

    /// <summary>The user changed something (the settings already have it).</summary>
    public event Action? Edited;

    public static string NameOf(TaskbarStyle style) => style switch
    {
        TaskbarStyle.Normal => "기본",
        TaskbarStyle.Opaque => "불투명",
        TaskbarStyle.Blur => "흐림",
        TaskbarStyle.Acrylic => "아크릴",
        _ => "투명",
    };

    private static string HintFor(TaskbarStyle style) => style switch
    {
        TaskbarStyle.Normal => "Windows의 원래 작업표시줄이에요.",
        TaskbarStyle.Opaque => "고른 색으로 꽉 채워요.",
        TaskbarStyle.Blur => "뒤가 뿌옇게 비쳐 보여요.",
        TaskbarStyle.Acrylic => "간유리처럼 뿌옇고 은은하게 비쳐 보여요.",
        _ => "뒤가 그대로 비쳐 보여요.",
    };

    private static string NoticeFor(GlassLoss loss) => loss switch
    {
        GlassLoss.None => "",
        GlassLoss.Invisible => "Windows 투명 효과가 꺼져 있어서 흐려지지 않고 [투명]과 똑같이 보여요. 설정에서 투명 효과를 켜면 흐려져요.",
        _ => "Windows 투명 효과가 꺼져 있어서 흐려지지 않고 단색으로 보여요. 설정에서 투명 효과를 켜면 흐려져요.",
    };

    /// <summary>"기본" has no colour of its own and "불투명" is always solid.</summary>
    public static bool HasStrength(TaskbarStyle style) => style is not (TaskbarStyle.Normal or TaskbarStyle.Opaque);

    /// <summary>"진하기" 0-100 of a 0xAARRGGBB colour.</summary>
    public static int StrengthOf(uint argb) => (int)Math.Round((argb >> 24) / 2.55);

    /// <summary>Starts editing another situation, with the colour picker folded.</summary>
    public void Show(TaskbarState state)
    {
        _state = state;
        ShowPicker(false);
        Refresh();
    }

    public void Refresh()
    {
        if (Feature is null) return;
        var look = Feature.Looks.For(_state);
        _refreshing = true; // setting the controls below must not count as the user changing them
        PreviewHint.Text = look.Enabled
            ? "펼쳐 둔 동안 작업표시줄에 미리 보여 줘요."
            : "펼쳐 둔 동안 작업표시줄에 미리 보여 줘요. 실제로 쓰려면 오른쪽 스위치를 켜세요.";
        PreviewHint.Visibility = _state == TaskbarState.Desktop ? Visibility.Collapsed : Visibility.Visible;
        foreach (RadioButton b in Styles.Children) b.IsChecked = (TaskbarStyle)b.Tag == look.Style;
        StyleHint.Text = HintFor(look.Style);
        var loss = Feature.LossOf(_state);
        GlassNoticeText.Text = NoticeFor(loss);
        GlassNotice.Visibility = loss == GlassLoss.None ? Visibility.Collapsed : Visibility.Visible;
        StyleHint.Visibility = loss == GlassLoss.None ? Visibility.Visible : Visibility.Collapsed; // it would not be true now
        ColorRow.Visibility = look.Style == TaskbarStyle.Normal ? Visibility.Collapsed : Visibility.Visible;
        Swatch.Background = new SolidColorBrush(ColorPicker.ToColor(look.Argb));
        Picker.Rgb = look.Argb;
        bool hasStrength = HasStrength(look.Style);
        StrengthRow.Visibility = hasStrength ? Visibility.Visible : Visibility.Collapsed;
        StrengthSlider.Value = StrengthOf(look.Argb);
        StrengthText.Text = $"{StrengthSlider.Value:0}%";
        InvisibleHint.Visibility = hasStrength && StrengthSlider.Value == 0 ? Visibility.Visible : Visibility.Collapsed;
        LineSwitch.IsChecked = look.ShowTopLine;
        _refreshing = false;
    }

    /// <summary>Saves what a drag or typing has changed so far.</summary>
    public void Commit()
    {
        if (!_unsaved) return;
        _unsaved = false;
        Feature?.Save();
    }

    private void Edit(Action<TaskbarLook> change, bool save)
    {
        if (_refreshing || Feature is null) return;
        _unsaved = !save;
        Feature.Edit(_state, change, save);
        Edited?.Invoke();
    }

    private void OnStyleChecked(object sender, RoutedEventArgs e)
    {
        var style = (TaskbarStyle)((RadioButton)sender).Tag;
        Edit(look => look.Style = style, save: true);
    }

    /// <summary>Settings > Personalization > Colors. The note goes away by itself once the effects are on.</summary>
    private void OnWindowsSettings(object sender, RoutedEventArgs e) => Updater.OpenPage("ms-settings:colors");

    private void OnLineToggled(object sender, RoutedEventArgs e)
    {
        bool show = LineSwitch.IsChecked == true;
        Edit(look => look.ShowTopLine = show, save: true);
    }

    private void OnColorButton(object sender, RoutedEventArgs e) => ShowPicker(PickerArea.Visibility != Visibility.Visible);

    private void ShowPicker(bool show)
    {
        PickerArea.Visibility = show ? Visibility.Visible : Visibility.Collapsed;
        ColorArrow.Angle = show ? 180 : 0;
    }

    private void OnStrengthChanged(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        uint alpha = (uint)Math.Round(e.NewValue * 2.55);
        Edit(look => look.Argb = (alpha << 24) | (look.Argb & 0xFFFFFFu), save: !_dragging);
    }

    private void OnStrengthDragStarted(object sender, DragStartedEventArgs e) => _dragging = true;

    private void OnStrengthDragCompleted(object sender, DragCompletedEventArgs e)
    {
        _dragging = false;
        Commit();
    }
}
