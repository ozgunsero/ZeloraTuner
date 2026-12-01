using System.Diagnostics;
using System.IO.MemoryMappedFiles;
using System.Runtime.InteropServices;

namespace ZeloraPulse.Telemetry.Interop;

/// <summary>Mirror of zelora::ipc::HookApi (ZeloraHookStatus.h).</summary>
public enum HookApi : uint
{
    None = 0,
    D3D11 = 1,
    D3D12 = 2,
    Vulkan = 3,
}

/// <summary>Mirror of zelora::ipc::HookState.</summary>
public enum HookState : uint
{
    Loading = 0,
    Waiting = 1,
    Drawing = 2,
    Hidden = 3,
    Failed = 4,
    Unloading = 5,
}

/// <summary>Mirror of zelora::ipc::HookStatus (272 bytes), mapping Local\ZeloraPulse_Hook_&lt;pid&gt;.</summary>
[StructLayout(LayoutKind.Sequential, Pack = 8)]
public unsafe struct HookStatus
{
    public const uint Magic = 0x4B4F4F48;
    public const int MessageChars = 96;

    public uint MagicValue;
    public ushort VersionMajor;
    public ushort VersionMinor;
    public uint ProcessId;
    public HookApi Api;
    public HookState State;
    public int LastError;
    public uint Width;
    public uint Height;
    public uint Format;
    public uint Reserved0;
    public ulong Presents;
    public ulong OverlayFrames;
    public ulong HeartbeatQpc;
    public long QpcFrequency;
    public float DrawCpuUsAvg;
    public float GameFps;
    public fixed char MessageBuffer[MessageChars];

    public readonly string Message
    {
        get
        {
            fixed (char* p = MessageBuffer)
            {
                var span = new ReadOnlySpan<char>(p, MessageChars);
                int end = span.IndexOf('\0');
                return new string(end < 0 ? span : span[..end]);
            }
        }
    }

    /// <summary>Milliseconds since the hook's last present (QPC is machine wide).</summary>
    public readonly double HeartbeatAgeMs =>
        QpcFrequency > 0 ? (Stopwatch.GetTimestamp() - (long)HeartbeatQpc) * 1000.0 / QpcFrequency : double.MaxValue;

    /// <summary>The overlay was drawn into a game frame within the last 1.5 s.</summary>
    public readonly bool IsDrawing => State == HookState.Drawing && HeartbeatAgeMs < 1500;
}

public static class HookStatusReader
{
    public const string StatusPrefix = @"Local\ZeloraPulse_Hook_";
    public const string UnloadPrefix = @"Local\ZeloraPulse_HookUnload_";

    /// <summary>Reads the hook status of a process; false when no hook runs in it.</summary>
    public static bool TryRead(uint processId, out HookStatus status)
    {
        status = default;
        if (processId == 0)
        {
            return false;
        }
        try
        {
            using MemoryMappedFile map = MemoryMappedFile.OpenExisting(StatusPrefix + processId, MemoryMappedFileRights.Read);
            using MemoryMappedViewAccessor view = map.CreateViewAccessor(0, Marshal.SizeOf<HookStatus>(), MemoryMappedFileAccess.Read);
            view.Read(0, out status);
            return status.MagicValue == HookStatus.Magic && status.VersionMajor == 1;
        }
        catch (FileNotFoundException)
        {
            return false;
        }
        catch (UnauthorizedAccessException)
        {
            return false;
        }
        catch (IOException)
        {
            return false;
        }
    }
}
