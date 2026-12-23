using System.Globalization;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Media;

namespace WindowFix.Controls;

/// <summary>
/// Picks an opaque colour: saturation/brightness square, hue bar, a few ready colours and a #RRGGBB box.
/// Sits inside the page instead of a popup, so it can't be cut off and the window keeps the focus.
/// </summary>
public partial class ColorPicker : UserControl
{
    private static readonly (string Name, uint Rgb)[] ReadyColors =
    [
        ("검정", 0x000000), ("회색", 0x5F6673), ("흰색", 0xFFFFFF), ("남색", 0x1F2A44),
        ("파랑", 0x3B5BDB), ("초록", 0x2F8A52), ("주황", 0xE8590C), ("분홍", 0xE64980),
    ];

    private const double KeyStep = 0.02;

    private uint _rgb;
    // Kept next to _rgb: black and grey have no hue, but the hue bar must not jump when the colour passes through them.
    private double _hue;        // 0-360
    private double _saturation; // 0-1
    private double _brightness; // 0-1
    private bool _refreshing;
    private bool _draggingHue;

    public ColorPicker()
    {
        InitializeComponent();
        foreach (var (name, rgb) in ReadyColors)
        {
            var dot = new Button { Style = (Style)Resources["ColorDot"], Background = new SolidColorBrush(ToColor(rgb)), ToolTip = name };
            AutomationProperties.SetName(dot, name);
            dot.Click += (_, _) => { PickRgb(rgb); Done?.Invoke(); };
            Dots.Children.Add(dot);
        }
        ShowColor();
    }

    /// <summary>The user picked another colour; raised on every step of a drag.</summary>
    public event Action? Picked;

    /// <summary>The user let go: a drag, a key press, a click or typing is over.</summary>
    public event Action? Done;

    /// <summary>0xRRGGBB. Setting it raises nothing; higher bits are ignored.</summary>
    public uint Rgb
    {
        get => _rgb;
        set
        {
            if ((value & 0xFFFFFFu) != _rgb) SetRgb(value & 0xFFFFFFu);
        }
    }

    public static Color ToColor(uint rgb) => Color.FromRgb((byte)(rgb >> 16), (byte)(rgb >> 8), (byte)rgb);

    private void SetRgb(uint rgb, bool updateCode = true)
    {
        _rgb = rgb;
        (_hue, _saturation, _brightness) = ToHsv(rgb, _hue);
        ShowColor(updateCode);
    }

    private void PickRgb(uint rgb, bool updateCode = true)
    {
        if (rgb == _rgb) return;
        SetRgb(rgb, updateCode);
        Picked?.Invoke();
    }

    private void PickHsv(double hue, double saturation, double brightness)
    {
        (_hue, _saturation, _brightness) = (hue, Math.Clamp(saturation, 0, 1), Math.Clamp(brightness, 0, 1));
        uint rgb = FromHsv(_hue, _saturation, _brightness);
        bool changed = rgb != _rgb;
        _rgb = rgb;
        ShowColor();
        if (changed) Picked?.Invoke();
    }

    private void ShowColor(bool updateCode = true)
    {
        _refreshing = true;
        Square.Background = new SolidColorBrush(ToColor(FromHsv(_hue, 1, 1)));
        Canvas.SetLeft(Cursor2D, _saturation * 200 - 7);
        Canvas.SetTop(Cursor2D, (1 - _brightness) * Square.Height - 7);
        HueBar.Value = _hue;
        if (updateCode) CodeBox.Text = $"#{_rgb:X6}";
        _refreshing = false;
    }

    // ---------- square ----------

    private void OnSquareDown(object sender, MouseButtonEventArgs e)
    {
        Square.Focus();
        Square.CaptureMouse();
        PickAt(e.GetPosition(Square));
        e.Handled = true;
    }

    private void OnSquareMove(object sender, MouseEventArgs e)
    {
        if (Square.IsMouseCaptured) PickAt(e.GetPosition(Square));
    }

    private void OnSquareUp(object sender, MouseButtonEventArgs e) => Square.ReleaseMouseCapture();

    private void OnSquareReleased(object sender, MouseEventArgs e) => Done?.Invoke();

    private void PickAt(Point p) => PickHsv(_hue, p.X / Square.ActualWidth, 1 - p.Y / Square.ActualHeight);

    private void OnSquareKey(object sender, KeyEventArgs e)
    {
        var (dx, dy) = e.Key switch
        {
            Key.Left => (-KeyStep, 0.0),
            Key.Right => (KeyStep, 0.0),
            Key.Up => (0.0, KeyStep),
            Key.Down => (0.0, -KeyStep),
            _ => (0.0, 0.0),
        };
        if (dx == 0 && dy == 0) return;
        PickHsv(_hue, _saturation + dx, _brightness + dy);
        Done?.Invoke();
        e.Handled = true;
    }

    // ---------- hue bar ----------

    private void OnHueChanged(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        if (_refreshing) return;
        PickHsv(e.NewValue, _saturation, _brightness);
        if (!_draggingHue) Done?.Invoke();
    }

    private void OnHueDragStarted(object sender, DragStartedEventArgs e) => _draggingHue = true;

    private void OnHueDragCompleted(object sender, DragCompletedEventArgs e)
    {
        _draggingHue = false;
        Done?.Invoke();
    }

    // ---------- #RRGGBB ----------

    private void OnCodeChanged(object sender, TextChangedEventArgs e)
    {
        if (!_refreshing && TryParse(CodeBox.Text, out uint rgb)) PickRgb(rgb, updateCode: false); // don't rewrite what is being typed
    }

    private void OnCodeLeft(object sender, KeyboardFocusChangedEventArgs e) => FinishCode();

    private void OnCodeKey(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Enter) FinishCode();
    }

    /// <summary>Tidies the text up, or puts the current colour back when it isn't a colour.</summary>
    private void FinishCode()
    {
        ShowColor();
        Done?.Invoke();
    }

    internal static bool TryParse(string text, out uint rgb)
    {
        text = text.Trim().TrimStart('#');
        rgb = 0;
        return text.Length == 6 && uint.TryParse(text, NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out rgb);
    }

    // ---------- colour math ----------

    /// <param name="fallbackHue">Hue to report for greys, which have none.</param>
    internal static (double Hue, double Saturation, double Brightness) ToHsv(uint rgb, double fallbackHue)
    {
        double r = (rgb >> 16 & 0xFF) / 255.0, g = (rgb >> 8 & 0xFF) / 255.0, b = (rgb & 0xFF) / 255.0;
        double max = Math.Max(r, Math.Max(g, b)), range = max - Math.Min(r, Math.Min(g, b));
        if (range == 0) return (fallbackHue, 0, max);
        double hue = max == r ? (g - b) / range : max == g ? 2 + (b - r) / range : 4 + (r - g) / range;
        return ((hue * 60 + 360) % 360, range / max, max);
    }

    internal static uint FromHsv(double hue, double saturation, double brightness)
    {
        uint Channel(double n)
        {
            double k = (n + hue / 60) % 6;
            return (uint)Math.Round((brightness - brightness * saturation * Math.Max(0, Math.Min(Math.Min(k, 4 - k), 1))) * 255);
        }
        return Channel(5) << 16 | Channel(3) << 8 | Channel(1);
    }
}
