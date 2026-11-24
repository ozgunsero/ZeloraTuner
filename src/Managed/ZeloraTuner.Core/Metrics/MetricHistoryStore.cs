using ZeloraTuner.Telemetry;
using ZeloraTuner.Telemetry.Interop;

namespace ZeloraTuner.Core.Metrics;

/// <summary>
/// Rolling history of every catalog metric (one sample per snapshot) for sparklines.
/// Fed on the telemetry thread; read by renderers. Fully preallocated.
/// </summary>
public sealed class MetricHistoryStore : ISnapshotConsumer
{
    private readonly float[] _samples;
    private readonly int _capacity;
    private readonly Lock _lock = new();
    private int _next;
    private int _count;
    private long _version;

    /// <param name="capacity">Samples per metric (1200 = 2 minutes at 10 Hz).</param>
    public MetricHistoryStore(int capacity = 1200)
    {
        ArgumentOutOfRangeException.ThrowIfLessThan(capacity, 2);
        _capacity = capacity;
        _samples = new float[capacity * MetricCatalog.Count];
    }

    public int Capacity => _capacity;

    public long Version => Interlocked.Read(ref _version);

    public void OnSnapshot(in TelemetrySnapshot snapshot)
    {
        lock (_lock)
        {
            for (int m = 0; m < MetricCatalog.Count; m++)
            {
                _samples[m * _capacity + _next] = MetricCatalog.Read((MetricId)m, in snapshot);
            }
            _next = (_next + 1) % _capacity;
            if (_count < _capacity)
            {
                _count++;
            }
        }
        Interlocked.Increment(ref _version);
    }

    /// <summary>Copies the most recent samples (oldest first). Returns the count copied.</summary>
    public int CopyRecent(MetricId metric, Span<float> destination)
    {
        lock (_lock)
        {
            int n = Math.Min(destination.Length, _count);
            int baseIndex = (int)metric * _capacity;
            int start = (_next - n + _capacity) % _capacity;
            for (int i = 0; i < n; i++)
            {
                destination[i] = _samples[baseIndex + (start + i) % _capacity];
            }
            return n;
        }
    }

    public void Clear()
    {
        lock (_lock)
        {
            _next = 0;
            _count = 0;
        }
        Interlocked.Increment(ref _version);
    }
}
