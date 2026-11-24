using ZeloraTuner.Telemetry.Interop;

namespace ZeloraTuner.Telemetry;

/// <summary>
/// Fixed-capacity history of the target's frame times, fed from the shared frame ring.
/// Written by the telemetry thread, read by renderers. Preallocated; no allocation per frame.
/// </summary>
public sealed class FrameTimeHistory
{
    private readonly float[] _frameTimes;
    private readonly bool[] _stutter;
    private readonly Lock _lock = new();
    private int _next;
    private int _count;
    private uint _processId;
    private long _version;

    public FrameTimeHistory(int capacity = 2048)
    {
        ArgumentOutOfRangeException.ThrowIfLessThan(capacity, 16);
        _frameTimes = new float[capacity];
        _stutter = new bool[capacity];
    }

    public int Capacity => _frameTimes.Length;

    /// <summary>Incremented on every append; renderers can skip redraws when unchanged.</summary>
    public long Version => Interlocked.Read(ref _version);

    public uint ProcessId
    {
        get
        {
            lock (_lock)
            {
                return _processId;
            }
        }
    }

    public void Append(ReadOnlySpan<FrameRecord> records)
    {
        if (records.IsEmpty)
        {
            return;
        }
        lock (_lock)
        {
            foreach (ref readonly FrameRecord r in records)
            {
                if (r.ProcessId != _processId || (r.Flags & FrameFlags.TargetChanged) != 0)
                {
                    _processId = r.ProcessId;
                    _count = 0;
                    _next = 0;
                }
                _frameTimes[_next] = r.FrameTimeMs;
                _stutter[_next] = (r.Flags & FrameFlags.Stutter) != 0;
                _next = (_next + 1) % _frameTimes.Length;
                if (_count < _frameTimes.Length)
                {
                    _count++;
                }
            }
        }
        Interlocked.Increment(ref _version);
    }

    public void Clear()
    {
        lock (_lock)
        {
            _count = 0;
            _next = 0;
            _processId = 0;
        }
        Interlocked.Increment(ref _version);
    }

    /// <summary>Copies up to destination.Length most recent frames, oldest first. Returns the count.</summary>
    public int CopyRecent(Span<float> frameTimes, Span<bool> stutter)
    {
        int max = Math.Min(frameTimes.Length, stutter.IsEmpty ? frameTimes.Length : stutter.Length);
        lock (_lock)
        {
            int n = Math.Min(max, _count);
            int start = (_next - n + _frameTimes.Length) % _frameTimes.Length;
            for (int i = 0; i < n; i++)
            {
                int idx = (start + i) % _frameTimes.Length;
                frameTimes[i] = _frameTimes[idx];
                if (!stutter.IsEmpty)
                {
                    stutter[i] = _stutter[idx];
                }
            }
            return n;
        }
    }
}
