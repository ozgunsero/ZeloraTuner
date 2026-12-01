using System.Text.Json;
using System.Text.Json.Serialization;
using System.Text.Json.Serialization.Metadata;
using ZeloraPulse.Core.Alerts;
using ZeloraPulse.Core.Layout;
using ZeloraPulse.Core.Profiles;
using ZeloraPulse.Core.Settings;

namespace ZeloraPulse.Core.Persistence;

[JsonSourceGenerationOptions(
    WriteIndented = true,
    PropertyNamingPolicy = JsonKnownNamingPolicy.CamelCase,
    UseStringEnumConverter = true,
    DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull,
    ReadCommentHandling = JsonCommentHandling.Skip,
    AllowTrailingCommas = true,
    AllowOutOfOrderMetadataProperties = true)]
[JsonSerializable(typeof(OverlayLayout))]
[JsonSerializable(typeof(AppSettings))]
[JsonSerializable(typeof(ProfileStore))]
[JsonSerializable(typeof(AlertRuleStore))]
[JsonSerializable(typeof(RuntimeState))]
[JsonSerializable(typeof(OverlayStatus))]
[JsonSerializable(typeof(Benchmarks.BenchmarkResult))]
public partial class ZeloraJsonContext : JsonSerializerContext;

/// <summary>%APPDATA%\ZeloraPulse layout (overridable for tests).</summary>
public sealed class AppDataPaths
{
    public AppDataPaths(string? root = null)
    {
        Root = root ?? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "ZeloraPulse");
    }

    public string Root { get; }
    public string Layouts => Path.Combine(Root, "layouts");
    public string Settings => Path.Combine(Root, "settings.json");
    public string Profiles => Path.Combine(Root, "profiles.json");
    public string Alerts => Path.Combine(Root, "alerts.json");
    public string Runtime => Path.Combine(Root, "runtime.json");
    public string OverlayStatus => Path.Combine(Root, "overlay-status.json");
    public string Benchmarks => Path.Combine(Root, "benchmarks");

    public string LayoutFile(string layoutId) => Path.Combine(Layouts, SanitizeId(layoutId) + ".json");

    public void EnsureCreated()
    {
        Directory.CreateDirectory(Root);
        Directory.CreateDirectory(Layouts);
    }

    public static string SanitizeId(string id)
    {
        var chars = id.Where(c => char.IsAsciiLetterOrDigit(c) || c is '-' or '_').ToArray();
        return chars.Length == 0 ? "layout" : new string(chars);
    }
}

public static class JsonStore
{
    public static string Serialize<T>(T value, JsonTypeInfo<T> typeInfo) => JsonSerializer.Serialize(value, typeInfo);

    public static T? Deserialize<T>(string json, JsonTypeInfo<T> typeInfo) => JsonSerializer.Deserialize(json, typeInfo);

    /// <summary>Loads a file; returns null when it is missing or unreadable (caller seeds defaults).</summary>
    public static T? TryLoad<T>(string path, JsonTypeInfo<T> typeInfo, out string? error)
        where T : class
    {
        error = null;
        if (!File.Exists(path))
        {
            return null;
        }
        try
        {
            return JsonSerializer.Deserialize(File.ReadAllText(path), typeInfo);
        }
        catch (Exception ex) when (ex is JsonException or IOException or UnauthorizedAccessException or NotSupportedException)
        {
            error = $"{Path.GetFileName(path)}: {ex.Message}";
            return null;
        }
    }

    /// <summary>
    /// Reads a file another process replaces atomically (e.g. overlay-status.json) without
    /// blocking that writer: the handle allows concurrent write and delete/rename.
    /// </summary>
    public static T? TryLoadShared<T>(string path, JsonTypeInfo<T> typeInfo)
        where T : class
    {
        try
        {
            using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            return JsonSerializer.Deserialize(stream, typeInfo);
        }
        catch (Exception ex) when (ex is JsonException or IOException or UnauthorizedAccessException or NotSupportedException)
        {
            return null;
        }
    }

    /// <summary>Atomic save: write a temp file next to the target, then replace it.</summary>
    public static void Save<T>(string path, T value, JsonTypeInfo<T> typeInfo)
    {
        string? directory = Path.GetDirectoryName(path);
        if (!string.IsNullOrEmpty(directory))
        {
            Directory.CreateDirectory(directory);
        }
        string temp = path + ".tmp";
        File.WriteAllText(temp, JsonSerializer.Serialize(value, typeInfo));
        File.Move(temp, path, overwrite: true);
    }
}
