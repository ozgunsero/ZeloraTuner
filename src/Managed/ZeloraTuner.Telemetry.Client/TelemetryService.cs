using System.Buffers;
using System.Runtime.InteropServices;
using ZeloraTuner.Telemetry.Interop;

namespace ZeloraTuner.Telemetry;

public enum ConnectionState
{
    Disconnected,
    Connected,
    Stale,
}

/// <summary>Receives every new snapshot on the telemetry thread. Must not block.</summary>
public interface ISnapshotConsumer
{
    void OnSnapshot(in TelemetrySnapshot snapshot);
}

/// <summary>Receives every frame record read from the broadcast ring (all processes), on the telemetry thread.</summary>
public interface IFrameConsumer
{
    void OnFrames(ReadOnlySpan<FrameRecord> frames);
}

/// <summary>
/// Background reader of the native telemetry channel.
/// One dedicated below-normal thread polls the channel at the configured interval, keeps the
/// latest snapshot in unmanaged memory and feeds the frame-time history and consumers.
/// Steady state performs no managed allocations (unmanaged snapshot buffers, pooled frame batch).
/// </summary>
public sealed unsafe class TelemetryService : IDisposable
{
    private readonly TelemetryReader _reader = new();
    private readonly List<ISnapshotConsumer> _consumers = [];
    private readonly List<IFrameConsumer> _frameConsumers = [];
    private readonly Lock _latestLock = new();
    private readonly ManualResetEventSlim _stop = new(false);
    private readonly TelemetrySnapshot* _work;
    private readonly TelemetrySnapshot* _latest;
    private Thread? _thread;
    private int _intervalMs;
    private volatile ConnectionState _state = ConnectionState.Disconnected;
    private volatile ChannelStatus _lastOpenStatus = ChannelStatus.NotFound;
    private volatile uint _capabilities;
    private volatile uint _writerPid;
    private long _latestPublishCount;
    private long _droppedFrames;
    private bool _hasLatest;

    public TelemetryService(int intervalMs = 100)
    {
        _intervalMs = Math.Clamp(intervalMs, 16, 2000);
        _work = (TelemetrySnapshot*)NativeMemory.AlignedAlloc((nuint)sizeof(TelemetrySnapshot), 64);
        _latest = (TelemetrySnapshot*)NativeMemory.AlignedAlloc((nuint)sizeof(TelemetrySnapshot), 64);
        NativeMemory.Clear(_work, (nuint)sizeof(TelemetrySnapshot));
        NativeMemory.Clear(_latest, (nuint)sizeof(TelemetrySnapshot));
    }

    public FrameTimeHistory Frames { get; } = new();

    public ConnectionState State => _state;

    public ChannelStatus LastOpenStatus => _lastOpenStatus;

    public SourceFlags Capabilities => (SourceFlags)_capabilities;

    public uint WriterProcessId => _writerPid;

    public long LatestPublishCount => Interlocked.Read(ref _latestPublishCount);

    public long DroppedFrames => Interlocked.Read(ref _droppedFrames);

    public int IntervalMs
    {
        get => Volatile.Read(ref _intervalMs);
        set => Volatile.Write(ref _intervalMs, Math.Clamp(value, 16, 2000));
    }

    /// <summary>Raised on the telemetry thread when the connection state changes.</summary>
    public event Action<ConnectionState>? StateChanged;

    public void AddConsumer(ISnapshotConsumer consumer)
    {
        if (_thread is not null)
        {
            throw new InvalidOperationException("Consumers must be registered before Start().");
        }
        _consumers.Add(consumer);
    }

    public void AddFrameConsumer(IFrameConsumer consumer)
    {
        if (_thread is not null)
        {
            throw new InvalidOperationException("Consumers must be registered before Start().");
        }
        _frameConsumers.Add(consumer);
    }

    public void Start()
    {
        if (_thread is not null)
        {
            return;
        }
        _stop.Reset();
        _thread = new Thread(Run)
        {
            IsBackground = true,
            Name = "Zelora.TelemetryClient",
            Priority = ThreadPriority.BelowNormal,
        };
        _thread.Start();
    }

    public void Stop()
    {
        _stop.Set();
        _thread?.Join();
        _thread = null;
        _reader.Close();
        SetState(ConnectionState.Disconnected);
    }

    /// <summary>Copies the latest snapshot. Returns false until the first snapshot arrived.</summary>
    public bool CopyLatest(ref TelemetrySnapshot destination)
    {
        lock (_latestLock)
        {
            if (!_hasLatest)
            {
                return false;
            }
            destination = *_latest;
            return true;
        }
    }

    private void SetState(ConnectionState state)
    {
        if (_state != state)
        {
            _state = state;
            StateChanged?.Invoke(state);
        }
    }

    private void Run()
    {
        FrameRecord[] batch = ArrayPool<FrameRecord>.Shared.Rent(1024);
        try
        {
            while (!_stop.IsSet)
            {
                if (!_reader.IsOpen && !TryConnect())
                {
                    _stop.Wait(1000);
                    continue;
                }
                Poll(batch);
                _stop.Wait(IntervalMs);
            }
        }
        finally
        {
            ArrayPool<FrameRecord>.Shared.Return(batch);
        }
    }

    private bool TryConnect()
    {
        ChannelStatus status = _reader.Open();
        _lastOpenStatus = status;
        if (status != ChannelStatus.Ok || _reader.State != WriterState.Running)
        {
            _reader.Close();
            SetState(ConnectionState.Disconnected);
            return false;
        }
        _writerPid = _reader.Header.WriterProcessId;
        Frames.Clear();
        SetState(ConnectionState.Connected);
        return true;
    }

    private void Poll(FrameRecord[] batch)
    {
        WriterState writer = _reader.State;
        if (writer == WriterState.Stopped)
        {
            _reader.Close();
            SetState(ConnectionState.Disconnected);
            return;
        }
        SetState(_reader.IsWriterAlive(3000) ? ConnectionState.Connected : ConnectionState.Stale);
        _capabilities = (uint)_reader.Capabilities;

        int n;
        do
        {
            n = _reader.ReadFrames(batch, out ulong dropped);
            if (dropped > 0)
            {
                Interlocked.Add(ref _droppedFrames, (long)dropped);
            }
            Frames.Append(batch.AsSpan(0, n));
            if (n > 0)
            {
                foreach (IFrameConsumer consumer in _frameConsumers)
                {
                    consumer.OnFrames(batch.AsSpan(0, n));
                }
            }
        }
        while (n == batch.Length);

        if (!_reader.TryReadSnapshot(ref *_work) || (long)_work->PublishCount == Interlocked.Read(ref _latestPublishCount))
        {
            return;
        }
        lock (_latestLock)
        {
            *_latest = *_work;
            _hasLatest = true;
        }
        Interlocked.Exchange(ref _latestPublishCount, (long)_work->PublishCount);
        foreach (ISnapshotConsumer consumer in _consumers)
        {
            consumer.OnSnapshot(in *_work);
        }
    }

    public void Dispose()
    {
        Stop();
        _reader.Dispose();
        _stop.Dispose();
        NativeMemory.AlignedFree(_work);
        NativeMemory.AlignedFree(_latest);
    }
}
