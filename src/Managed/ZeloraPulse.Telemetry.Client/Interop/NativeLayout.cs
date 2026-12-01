// =====================================================================================
//  C# mirror of src/Native/ZeloraPulse.SharedIPC/include/ZeloraSharedMemory.h (v1.0).
//  Every struct is blittable and is read by reinterpreting mapped memory: no marshalling,
//  no allocation. Sizes are verified at runtime by LayoutGuard (and by the test suite).
// =====================================================================================
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace ZeloraPulse.Telemetry.Interop;

public static class IpcConstants
{
    public const string MappingName = @"Local\ZeloraPulse_Telemetry_v1";
    public const uint Magic = 0x54524C5Au;   // "ZLRT"
    public const ushort VersionMajor = 1;
    public const ushort VersionMinor = 0;
    public const int MaxLogicalCpus = 128;
    public const int MaxGpus = 4;
    public const int NameChars = 64;
    public const int FrameRingCapacity = 4096;
}

public enum GraphicsApi : uint
{
    Unknown = 0,
    Dxgi = 1,
    D3D9 = 2,
    KernelPresent = 3,
}

public enum WriterState : uint
{
    Stopped = 0,
    Initializing = 1,
    Running = 2,
}

[Flags]
public enum SourceFlags : uint
{
    None = 0,
    EtwPresent = 1u << 0,
    EtwEventIdFilter = 1u << 1,
    Pdh = 1u << 2,
    Dxgi = 1u << 3,
    Nvml = 1u << 4,
    HwInfo = 1u << 5,
    Icmp = 1u << 6,
    Win32 = 1u << 7,
}

[Flags]
public enum FrameFlags : uint
{
    None = 0,
    Stutter = 1u << 0,
    TargetChanged = 1u << 1,
    ForegroundTarget = 1u << 2,
}

[StructLayout(LayoutKind.Sequential, Pack = 8)]
public unsafe struct FrameStats
{
    public uint TargetPid;
    public GraphicsApi Api;
    public fixed char ProcessName[IpcConstants.NameChars];
    public ulong TotalFrames;
    public ulong LastPresentQpc;
    public float InstantFps;
    public float AverageFps;
    public float OnePercentLowFps;
    public float PointOnePercentLowFps;
    public float FrameTimeMs;
    public float FrameTimeAvgMs;
    public float FrameTimeP99Ms;
    public float FrameTimeP999Ms;
    public float FrameTimeMinMs;
    public float FrameTimeMaxMs;
    public float PresentApiMs;
    public float WindowSeconds;
    public uint WindowFrameCount;
    public uint StutterCountWindow;
    public ulong StutterCountTotal;
    public FrameFlags Flags;
    public uint EtwEventsLost;

    public readonly string GetProcessName()
    {
        fixed (char* p = ProcessName)
        {
            return NativeText.FromFixed(p, IpcConstants.NameChars);
        }
    }

    public readonly bool ProcessNameEquals(ReadOnlySpan<char> other)
    {
        fixed (char* p = ProcessName)
        {
            return NativeText.AsSpan(p, IpcConstants.NameChars).Equals(other, StringComparison.OrdinalIgnoreCase);
        }
    }
}

[StructLayout(LayoutKind.Sequential, Pack = 8)]
public struct CpuCoreSample
{
    public float LoadPct;
    public float EffectiveMhz;
    public float TempC;
    public float Reserved;
}

[InlineArray(IpcConstants.MaxLogicalCpus)]
public struct CpuCoreArray
{
    private CpuCoreSample _element0;
}

[StructLayout(LayoutKind.Sequential, Pack = 8)]
public unsafe struct CpuStats
{
    public fixed char Name[IpcConstants.NameChars];
    public uint LogicalCount;
    public uint PhysicalCount;
    public float TotalLoadPct;
    public float MaxCoreLoadPct;
    public uint MaxCoreLoadIndex;
    public float AvgEffectiveMhz;
    public float MaxEffectiveMhz;
    public float BaseMhz;
    public float PackageTempC;
    public float MaxCoreTempC;
    public float PackagePowerW;
    public SourceFlags Sources;
    public CpuCoreArray Cores;

    public readonly string GetName()
    {
        fixed (char* p = Name)
        {
            return NativeText.FromFixed(p, IpcConstants.NameChars);
        }
    }

    public readonly bool ProcessorNameIs(ReadOnlySpan<char> other)
    {
        fixed (char* p = Name)
        {
            return NativeText.AsSpan(p, IpcConstants.NameChars).SequenceEqual(other);
        }
    }
}

[StructLayout(LayoutKind.Sequential, Pack = 8)]
public unsafe struct GpuStats
{
    public fixed char Name[IpcConstants.NameChars];
    public uint VendorId;
    public uint DeviceId;
    public ulong AdapterLuid;
    public ulong VramUsedBytes;
    public ulong VramTotalBytes;
    public float CoreClockMhz;
    public float MemClockMhz;
    public float LoadPct;
    public float MemControllerLoadPct;
    public float TempC;
    public float HotspotC;
    public float MemJunctionC;
    public float PowerW;
    public float PowerLimitW;
    public float FanRpm;
    public float FanPct;
    public SourceFlags Sources;

    public readonly string GetName()
    {
        fixed (char* p = Name)
        {
            return NativeText.FromFixed(p, IpcConstants.NameChars);
        }
    }

    public readonly bool NameIs(ReadOnlySpan<char> other)
    {
        fixed (char* p = Name)
        {
            return NativeText.AsSpan(p, IpcConstants.NameChars).SequenceEqual(other);
        }
    }
}

[InlineArray(IpcConstants.MaxGpus)]
public struct GpuArray
{
    private GpuStats _element0;
}

[StructLayout(LayoutKind.Sequential, Pack = 8)]
public struct MemoryStats
{
    public ulong PhysUsedBytes;
    public ulong PhysTotalBytes;
    public ulong CommitUsedBytes;
    public ulong CommitLimitBytes;
    public float LoadPct;
    public float PageFaultsPerSec;
    public float HardFaultsPerSec;
    public SourceFlags Sources;
}

[StructLayout(LayoutKind.Sequential, Pack = 8)]
public struct DiskStats
{
    public double ReadBytesPerSec;
    public double WriteBytesPerSec;
    public float ActiveTimePct;
    public SourceFlags Sources;
}

[StructLayout(LayoutKind.Sequential, Pack = 8)]
public unsafe struct NetworkStats
{
    public double RxBytesPerSec;
    public double TxBytesPerSec;
    public float PingMs;
    public float JitterMs;
    public float PacketLossPct;
    public SourceFlags Sources;
    public fixed char PingTarget[IpcConstants.NameChars];

    public readonly string GetPingTarget()
    {
        fixed (char* p = PingTarget)
        {
            return NativeText.FromFixed(p, IpcConstants.NameChars);
        }
    }
}

[StructLayout(LayoutKind.Sequential, Pack = 8)]
public struct TelemetrySnapshot
{
    public ulong PublishCount;
    public ulong TimestampQpc;
    public long UnixTimeMs;
    public uint GpuCount;
    public uint PrimaryGpuIndex;
    public FrameStats Frame;
    public CpuStats Cpu;
    public GpuArray Gpus;
    public MemoryStats Memory;
    public DiskStats Disk;
    public NetworkStats Network;

    /// <summary>Primary GPU (DXGI high-performance order), or a zeroed entry when none.</summary>
    public static ref readonly GpuStats GetPrimaryGpu(ref readonly TelemetrySnapshot s) =>
        ref s.Gpus[s.GpuCount > 0 && s.PrimaryGpuIndex < IpcConstants.MaxGpus ? (int)s.PrimaryGpuIndex : 0];
}

[StructLayout(LayoutKind.Sequential, Pack = 8)]
public struct FrameRecord
{
    public ulong Sequence;
    public ulong PresentQpc;
    public uint ProcessId;
    public float FrameTimeMs;
    public float PresentApiMs;
    public FrameFlags Flags;
}

[StructLayout(LayoutKind.Sequential, Pack = 8)]
public unsafe struct SharedHeader
{
    public uint Magic;
    public ushort VersionMajor;
    public ushort VersionMinor;
    public uint HeaderSize;
    public uint TotalSize;
    public uint SnapshotOffset;
    public uint SnapshotSize;
    public uint SnapshotSeqOffset;
    public uint RingHeaderOffset;
    public uint RingSlotsOffset;
    public uint RingCapacity;
    public uint RingSlotSize;
    public uint WriterProcessId;
    public uint WriterState;
    public uint Capabilities;
    public long QpcFrequency;
    public ulong SessionId;
    public ulong Heartbeat;
    public ulong HeartbeatQpc;
    public uint PublishIntervalMs;
    public uint Reserved0;
    public fixed byte Reserved[160];
}

/// <summary>Binary contract sizes, identical to the static_asserts in ZeloraSharedMemory.h.</summary>
public static class LayoutGuard
{
    public const int FrameStatsSize = 224;
    public const int CpuStatsSize = 2224;
    public const int GpuStatsSize = 208;
    public const int MemoryStatsSize = 48;
    public const int DiskStatsSize = 24;
    public const int NetworkStatsSize = 160;
    public const int SnapshotSize = 3544;
    public const int FrameRecordSize = 32;
    public const int HeaderSize = 256;
    public const int TotalSize = 135040;

    public static IReadOnlyList<string> Validate()
    {
        var errors = new List<string>();
        void Expect<T>(int expected)
        {
            int actual = Unsafe.SizeOf<T>();
            if (actual != expected)
            {
                errors.Add($"{typeof(T).Name}: {actual} != {expected}");
            }
        }
        Expect<FrameStats>(FrameStatsSize);
        Expect<CpuCoreSample>(16);
        Expect<CpuStats>(CpuStatsSize);
        Expect<GpuStats>(GpuStatsSize);
        Expect<MemoryStats>(MemoryStatsSize);
        Expect<DiskStats>(DiskStatsSize);
        Expect<NetworkStats>(NetworkStatsSize);
        Expect<TelemetrySnapshot>(SnapshotSize);
        Expect<FrameRecord>(FrameRecordSize);
        Expect<SharedHeader>(HeaderSize);
        TelemetrySnapshot s = default;
        ref byte origin = ref Unsafe.As<TelemetrySnapshot, byte>(ref s);
        Offset(errors, ref origin, nameof(s.Frame), ref s.Frame, 32);
        Offset(errors, ref origin, nameof(s.Cpu), ref s.Cpu, 256);
        Offset(errors, ref origin, nameof(s.Gpus), ref s.Gpus, 2480);
        Offset(errors, ref origin, nameof(s.Memory), ref s.Memory, 3312);
        Offset(errors, ref origin, nameof(s.Disk), ref s.Disk, 3360);
        Offset(errors, ref origin, nameof(s.Network), ref s.Network, 3384);
        return errors;
    }

    private static void Offset<T>(List<string> errors, ref byte origin, string field, ref T member, int expected)
    {
        int actual = (int)Unsafe.ByteOffset(ref origin, ref Unsafe.As<T, byte>(ref member));
        if (actual != expected)
        {
            errors.Add($"TelemetrySnapshot.{field}: offset {actual} != {expected}");
        }
    }
}

internal static unsafe class NativeText
{
    public static ReadOnlySpan<char> AsSpan(char* p, int capacity)
    {
        var span = new ReadOnlySpan<char>(p, capacity);
        int end = span.IndexOf('\0');
        return end < 0 ? span : span[..end];
    }

    public static string FromFixed(char* p, int capacity) => new(AsSpan(p, capacity));
}
