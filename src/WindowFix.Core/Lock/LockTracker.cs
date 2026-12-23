using WindowFix.Core.Apply;
using WindowFix.Core.Layout;
using WindowFix.Core.Matching;
using WindowFix.Core.Model;

namespace WindowFix.Core.Lock;

public enum LockAction { None, Revert, PlaceNew }

public readonly record struct LockDecision(LockAction Action, PixelRect Target, bool Maximize)
{
    public TimeSpan? RetryAfter { get; init; }

    /// <summary>The entry wants the window always on top (re-asserted whenever it is placed).</summary>
    public bool TopMost { get; init; }

    public static LockDecision None { get; } = new(LockAction.None, default, false);
}

/// <summary>Holds which window belongs to which preset entry and decides what to do on each window event. No OS calls.</summary>
public sealed class LockTracker(Preset preset, Func<IReadOnlyList<MonitorInfo>> monitors, SnapBackPolicy policy,
    Func<int, IReadOnlyList<WindowInfo>>? processWindows = null)
{
    private readonly Dictionary<nint, Guid> _bound = [];

    public Preset Preset => preset;
    public IReadOnlyDictionary<nint, Guid> Bound => _bound;

    /// <summary>Some entry has no window yet — only then are newly shown windows worth looking at.</summary>
    public bool HasUnboundEntries => preset.Windows.Any(e => !_bound.ContainsValue(e.Id));

    public void BindInitial(IEnumerable<EntryResult> applied)
    {
        foreach (var r in applied)
            if (r.Outcome == ApplyOutcome.Applied && r.Handle != 0) _bound[r.Handle] = r.EntryId;
    }

    public LockDecision OnShown(WindowInfo w)
    {
        if (_bound.ContainsKey(w.Handle)) return OnLocationChanged(w);
        if (!WindowMatcher.IsCandidate(w)) return LockDecision.None;

        var boundIds = _bound.Values.ToHashSet();
        IReadOnlyList<WindowInfo>? siblings = null;
        IReadOnlyList<WindowInfo> Siblings() => siblings ??= processWindows?.Invoke(w.ProcessId) ?? [];
        var entry = preset.Windows.FirstOrDefault(e =>
            !boundIds.Contains(e.Id) && WindowMatcher.Matches(e.Match, w) &&
            !(WindowMatcher.MayBeDecoy(e.Match, w) && WindowMatcher.IsDecoy(e.Match, w, Siblings())));
        if (entry is null) return LockDecision.None;

        var target = TargetOf(entry);
        if (target is null) return LockDecision.None;

        _bound[w.Handle] = entry.Id;
        return new LockDecision(LockAction.PlaceNew, target.Value, entry.Maximized) { TopMost = entry.AlwaysOnTop };
    }

    /// <param name="userInitiated">The user dragged the frame (move/size loop ended). Always snap back and don't spend the
    /// app-fight budget — the budget exists only for apps that keep moving themselves.</param>
    public LockDecision OnLocationChanged(WindowInfo w, bool userInitiated = false)
    {
        if (!_bound.TryGetValue(w.Handle, out var id)) return LockDecision.None;
        var entry = preset.Windows.FirstOrDefault(e => e.Id == id);
        if (entry is null) return LockDecision.None;
        if (w.IsMinimized && !entry.NoMinimize) return LockDecision.None; // minimizing is allowed unless the entry forbids it

        var target = TargetOf(entry);
        if (target is null) return LockDecision.None;
        if (w.IsMinimized) return new LockDecision(LockAction.Revert, target.Value, entry.Maximized) { TopMost = entry.AlwaysOnTop };

        bool inPlace = entry.Maximized ? w.IsMaximized : !w.IsMaximized && w.Rect == target.Value;
        if (inPlace) return LockDecision.None;

        if (userInitiated) return new LockDecision(LockAction.Revert, target.Value, entry.Maximized) { TopMost = entry.AlwaysOnTop };
        return policy.ShouldRevert(w.Handle)
            ? new LockDecision(LockAction.Revert, target.Value, entry.Maximized) { TopMost = entry.AlwaysOnTop }
            : LockDecision.None with { RetryAfter = policy.CooldownRemaining(w.Handle) };
    }

    /// <summary>Whether this entry currently has a live window.</summary>
    public bool IsBound(Guid entryId) => _bound.ContainsValue(entryId);

    public void OnDestroyed(nint hwnd)
    {
        _bound.Remove(hwnd);
        policy.Forget(hwnd);
    }

    private PixelRect? TargetOf(WindowEntry entry)
    {
        var monitor = MonitorResolver.Resolve(entry.Monitor, monitors());
        return monitor is null ? null : PresetApplier.TargetRect(entry, monitor);
    }
}
