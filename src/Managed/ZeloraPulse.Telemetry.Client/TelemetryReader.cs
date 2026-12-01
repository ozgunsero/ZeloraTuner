using System.Diagnostics;
using System.IO.MemoryMappedFiles;
using System.Runtime.CompilerServices;
using ZeloraPulse.Telemetry.Interop;

namespace ZeloraPulse.Telemetry;

public enum ChannelStatus
{
    Ok,
    NotFound,
    AccessDenied,
    IncompatibleVersion,
    InvalidLayout,
}

/// <summary>
/// Read-only view of the native shared memory channel. Implements the seqlock snapshot
/// read and the per-slot sequenced frame-ring read described in ZeloraSharedMemory.h.
/// All reads go straight from mapped memory into caller-owned buffers: zero allocation.
/// Not thread-safe: one reader instance per consuming thread.
/// </summary>
public sealed unsafe class TelemetryReader : IDisposable
{
    private MemoryMappedFile? _file;
    private MemoryMappedViewAccessor? _view;
    private byte* _base;
    private SharedHeader* _header;
    private ulong* _snapshotSeq;
    private byte* _snapshot;
    private ulong* _ringWriteIndex;
    private FrameRecord* _slots;
    private uint _ringMask;
    private ulong _cursor;
    private ulong _sessionId;

    static TelemetryReader()
    {
        IReadOnlyList<string> errors = LayoutGuard.Validate();
        if (errors.Count > 0)
        {
            throw new InvalidOperationException("Shared memory mirror structs do not match the native layout: " + string.Join("; ", errors));
        }
    }

    public bool IsOpen => _base != null;

    public ref readonly SharedHeader Header => ref *_header;

    public WriterState State => (WriterState)Volatile.Read(ref _header->WriterState);

    public SourceFlags Capabilities => (SourceFlags)Volatile.Read(ref _header->Capabilities);

    public ChannelStatus Open()
    {
        Close();
        try
        {
            _file = MemoryMappedFile.OpenExisting(IpcConstants.MappingName, MemoryMappedFileRights.Read);
            _view = _file.CreateViewAccessor(0, 0, MemoryMappedFileAccess.Read);
        }
        catch (FileNotFoundException)
        {
            Close();
            return ChannelStatus.NotFound;
        }
        catch (UnauthorizedAccessException)
        {
            Close();
            return ChannelStatus.AccessDenied;
        }
        catch (IOException)
        {
            Close();
            return ChannelStatus.NotFound;
        }

        byte* pointer = null;
        _view.SafeMemoryMappedViewHandle.AcquirePointer(ref pointer);
        _base = pointer + _view.PointerOffset;
        _header = (SharedHeader*)_base;
        long capacity = _view.Capacity;

        if (capacity < LayoutGuard.HeaderSize || Volatile.Read(ref _header->Magic) != IpcConstants.Magic)
        {
            Close();
            return ChannelStatus.InvalidLayout;
        }
        SharedHeader h = *_header;
        if (h.VersionMajor != IpcConstants.VersionMajor || h.TotalSize > capacity)
        {
            Close();
            return ChannelStatus.IncompatibleVersion;
        }
        if (h.SnapshotSize < LayoutGuard.SnapshotSize || h.RingSlotSize < LayoutGuard.FrameRecordSize ||
            h.RingCapacity == 0 || (h.RingCapacity & (h.RingCapacity - 1)) != 0 ||
            h.SnapshotOffset + (long)h.SnapshotSize > capacity ||
            h.RingSlotsOffset + (long)h.RingCapacity * h.RingSlotSize > capacity)
        {
            Close();
            return ChannelStatus.InvalidLayout;
        }

        // Offsets come from the header (minor-version tolerant), not from compile-time constants.
        _snapshotSeq = (ulong*)(_base + h.SnapshotSeqOffset);
        _snapshot = _base + h.SnapshotOffset;
        _ringWriteIndex = (ulong*)(_base + h.RingHeaderOffset);
        _slots = (FrameRecord*)(_base + h.RingSlotsOffset);
        _ringMask = h.RingCapacity - 1;
        _sessionId = Volatile.Read(ref _header->SessionId);
        SeekToLatest();
        return ChannelStatus.Ok;
    }

    public void Close()
    {
        if (_view is not null)
        {
            if (_base != null)
            {
                _view.SafeMemoryMappedViewHandle.ReleasePointer();
            }
            _view.Dispose();
            _view = null;
        }
        _file?.Dispose();
        _file = null;
        _base = null;
        _header = null;
        _cursor = 0;
        _sessionId = 0;
    }

    public void Dispose() => Close();

    /// <summary>Milliseconds since the writer's last heartbeat (uint.MaxValue if unknown).</summary>
    public uint HeartbeatAgeMs()
    {
        ulong last = Volatile.Read(ref _header->HeartbeatQpc);
        long freq = _header->QpcFrequency;
        if (last == 0 || freq <= 0)
        {
            return uint.MaxValue;
        }
        ulong now = (ulong)Stopwatch.GetTimestamp();   // QueryPerformanceCounter on Windows
        if (now <= last)
        {
            return 0;
        }
        ulong ms = (now - last) * 1000UL / (ulong)freq;
        return ms > uint.MaxValue ? uint.MaxValue : (uint)ms;
    }

    public bool IsWriterAlive(uint staleAfterMs = 2000) =>
        IsOpen && State == WriterState.Running && HeartbeatAgeMs() <= staleAfterMs;

    /// <summary>Seqlock read of the latest snapshot into <paramref name="destination"/>.</summary>
    public bool TryReadSnapshot(ref TelemetrySnapshot destination, int maxRetries = 64)
    {
        if (_base == null)
        {
            return false;
        }
        for (int attempt = 0; attempt < maxRetries; attempt++)
        {
            ulong s1 = Volatile.Read(ref *_snapshotSeq);
            if (s1 != 0 && (s1 & 1UL) == 0)
            {
                Unsafe.CopyBlockUnaligned(ref Unsafe.As<TelemetrySnapshot, byte>(ref destination), ref *_snapshot, (uint)LayoutGuard.SnapshotSize);
                Interlocked.MemoryBarrier();
                if (Volatile.Read(ref *_snapshotSeq) == s1)
                {
                    return true;
                }
            }
            Thread.SpinWait(8);
        }
        return false;
    }

    public void SeekToLatest()
    {
        if (_base != null)
        {
            _cursor = Volatile.Read(ref *_ringWriteIndex);
        }
    }

    /// <summary>Copies frame records published since the previous call (oldest first).</summary>
    public int ReadFrames(Span<FrameRecord> destination, out ulong dropped)
    {
        dropped = 0;
        if (_base == null || destination.IsEmpty)
        {
            return 0;
        }
        ulong session = Volatile.Read(ref _header->SessionId);
        if (session != _sessionId)
        {
            _sessionId = session;
            _cursor = 0;
        }
        ulong head = Volatile.Read(ref *_ringWriteIndex);
        ulong capacity = _ringMask + 1UL;
        if (_cursor > head)
        {
            _cursor = head;
        }
        if (head - _cursor > capacity)
        {
            dropped += head - capacity - _cursor;
            _cursor = head - capacity;
        }
        int count = 0;
        while (_cursor < head && count < destination.Length)
        {
            FrameRecord* slot = _slots + (_cursor & _ringMask);
            ulong expected = _cursor + 1;
            if (Volatile.Read(ref slot->Sequence) == expected)
            {
                destination[count] = *slot;
                Interlocked.MemoryBarrier();
                if (Volatile.Read(ref slot->Sequence) == expected)
                {
                    count++;
                }
                else
                {
                    dropped++;
                }
            }
            else
            {
                dropped++;
            }
            _cursor++;
        }
        return count;
    }
}
