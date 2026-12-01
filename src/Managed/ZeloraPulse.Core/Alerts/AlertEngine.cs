using System.Collections.ObjectModel;
using ZeloraPulse.Core.Common;
using ZeloraPulse.Core.Metrics;
using ZeloraPulse.Telemetry.Interop;

namespace ZeloraPulse.Core.Alerts;

public enum CompareOp
{
    Greater,
    GreaterOrEqual,
    Less,
    LessOrEqual,
}

public enum AlertSeverity
{
    Normal = 0,
    Warning = 1,
    Critical = 2,
}

public sealed class AlertRule : ObservableObject
{
    public string Id { get; set => SetProperty(ref field, value); } = Guid.NewGuid().ToString("N")[..8];
    public bool Enabled { get; set => SetProperty(ref field, value); } = true;
    public MetricId Metric { get; set => SetProperty(ref field, value); } = MetricId.GpuHotspot;
    public CompareOp Op { get; set => SetProperty(ref field, value); } = CompareOp.Greater;
    public double Threshold { get; set => SetProperty(ref field, value); } = 85;
    /// <summary>Distance the value must move back past the threshold before the alert clears.</summary>
    public double Hysteresis { get; set => SetProperty(ref field, value); } = 2;
    /// <summary>Condition must hold this long before the alert fires (filters spikes).</summary>
    public int MinDurationMs { get; set => SetProperty(ref field, value); } = 1000;
    public AlertSeverity Severity { get; set => SetProperty(ref field, value); } = AlertSeverity.Warning;
    public bool PlaySound { get; set => SetProperty(ref field, value); } = true;
    public bool ShowVisual { get; set => SetProperty(ref field, value); } = true;
}

public sealed class AlertRuleStore
{
    public List<AlertRule> Rules { get; set; } = [];

    public static AlertRuleStore CreateDefaults() => new()
    {
        Rules =
        [
            new AlertRule { Metric = MetricId.GpuHotspot, Op = CompareOp.Greater, Threshold = 85, Severity = AlertSeverity.Warning },
            new AlertRule { Metric = MetricId.GpuHotspot, Op = CompareOp.Greater, Threshold = 95, Severity = AlertSeverity.Critical },
            new AlertRule { Metric = MetricId.GpuTemp, Op = CompareOp.Greater, Threshold = 83, Severity = AlertSeverity.Warning },
            new AlertRule { Metric = MetricId.CpuPackageTemp, Op = CompareOp.Greater, Threshold = 90, Severity = AlertSeverity.Warning },
            new AlertRule { Metric = MetricId.GpuVramPct, Op = CompareOp.Greater, Threshold = 95, Hysteresis = 3, Severity = AlertSeverity.Warning },
            new AlertRule { Metric = MetricId.NetPing, Op = CompareOp.Greater, Threshold = 100, Hysteresis = 10, MinDurationMs = 3000, Severity = AlertSeverity.Warning, PlaySound = false },
            new AlertRule { Metric = MetricId.FpsLow1, Op = CompareOp.Less, Threshold = 30, Hysteresis = 3, MinDurationMs = 3000, Severity = AlertSeverity.Warning, PlaySound = false },
        ],
    };
}

public sealed class ActiveAlert : ObservableObject
{
    public ActiveAlert(AlertRule rule, float value, DateTime since)
    {
        Rule = rule;
        Value = value;
        Since = since;
    }

    public AlertRule Rule { get; }
    public float Value { get; set => SetProperty(ref field, value); }
    public DateTime Since { get; }
}

public readonly record struct AlertTransition(AlertRule Rule, bool Raised, float Value);

/// <summary>
/// Evaluates threshold rules against snapshots with duration filtering and hysteresis.
/// Single-threaded (UI thread at the dashboard refresh rate).
/// </summary>
public sealed class AlertEngine
{
    private sealed class RuleState
    {
        public long PendingSinceMs = -1;
        public ActiveAlert? Active;
    }

    private readonly Dictionary<AlertRule, RuleState> _states = new(ReferenceEqualityComparer.Instance);
    private readonly AlertSeverity[] _metricSeverity = new AlertSeverity[MetricCatalog.Count];
    private readonly List<AlertTransition> _transitions = [];

    public ObservableCollection<AlertRule> Rules { get; } = [];

    public ObservableCollection<ActiveAlert> ActiveAlerts { get; } = [];

    public AlertSeverity SeverityOf(MetricId metric) => _metricSeverity[(int)metric];

    public AlertSeverity HighestSeverity { get; private set; }

    /// <summary>Evaluates every enabled rule. Returns the alerts raised / cleared in this pass.</summary>
    public IReadOnlyList<AlertTransition> Evaluate(in TelemetrySnapshot snapshot, long nowMs)
    {
        _transitions.Clear();
        Array.Clear(_metricSeverity);
        HighestSeverity = AlertSeverity.Normal;

        foreach (AlertRule rule in Rules)
        {
            if (!_states.TryGetValue(rule, out RuleState? state))
            {
                state = new RuleState();
                _states[rule] = state;
            }
            float value = MetricCatalog.Read(rule.Metric, in snapshot);
            if (!rule.Enabled || !float.IsFinite(value))
            {
                state.PendingSinceMs = -1;
                Clear(rule, state, value);
                continue;
            }

            if (state.Active is null)
            {
                if (IsTriggered(rule, value))
                {
                    if (state.PendingSinceMs < 0)
                    {
                        state.PendingSinceMs = nowMs;
                    }
                    if (nowMs - state.PendingSinceMs >= rule.MinDurationMs)
                    {
                        state.Active = new ActiveAlert(rule, value, DateTime.Now);
                        ActiveAlerts.Add(state.Active);
                        _transitions.Add(new AlertTransition(rule, true, value));
                    }
                }
                else
                {
                    state.PendingSinceMs = -1;
                }
            }
            else if (IsCleared(rule, value))
            {
                state.PendingSinceMs = -1;
                Clear(rule, state, value);
            }
            else
            {
                state.Active.Value = value;
            }

            if (state.Active is not null)
            {
                ref AlertSeverity slot = ref _metricSeverity[(int)rule.Metric];
                if (rule.Severity > slot)
                {
                    slot = rule.Severity;
                }
                if (rule.Severity > HighestSeverity)
                {
                    HighestSeverity = rule.Severity;
                }
            }
        }

        // Forget state of rules that were deleted.
        if (_states.Count > Rules.Count)
        {
            foreach (AlertRule stale in _states.Keys.Where(r => !Rules.Contains(r)).ToList())
            {
                Clear(stale, _states[stale], float.NaN);
                _states.Remove(stale);
            }
        }
        return _transitions;
    }

    public void Reset()
    {
        foreach ((AlertRule rule, RuleState state) in _states)
        {
            Clear(rule, state, float.NaN);
        }
        _states.Clear();
        Array.Clear(_metricSeverity);
        HighestSeverity = AlertSeverity.Normal;
    }

    private void Clear(AlertRule rule, RuleState state, float value)
    {
        if (state.Active is null)
        {
            return;
        }
        ActiveAlerts.Remove(state.Active);
        state.Active = null;
        _transitions.Add(new AlertTransition(rule, false, value));
    }

    public static bool IsTriggered(AlertRule rule, double value) => rule.Op switch
    {
        CompareOp.Greater => value > rule.Threshold,
        CompareOp.GreaterOrEqual => value >= rule.Threshold,
        CompareOp.Less => value < rule.Threshold,
        CompareOp.LessOrEqual => value <= rule.Threshold,
        _ => false,
    };

    public static bool IsCleared(AlertRule rule, double value)
    {
        double h = Math.Max(0, rule.Hysteresis);
        return rule.Op switch
        {
            CompareOp.Greater or CompareOp.GreaterOrEqual => value < rule.Threshold - h,
            CompareOp.Less or CompareOp.LessOrEqual => value > rule.Threshold + h,
            _ => true,
        };
    }
}
