using System.Diagnostics;
using System.IO;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;

namespace ZeloraTuner.DesktopHub.Services;

/// <summary>
/// Locates the native companion files (engine, overlay, injector, hook DLL, Vulkan layer manifest,
/// license texts). A regular install keeps them next to the hub. The single-file build
/// (tools/make_release.ps1, <c>-p:ZeloraSingleFile=true</c>) embeds them as <c>Payload/…</c> resources;
/// they are then extracted to <c>%LOCALAPPDATA%\ZeloraTuner\bin\&lt;content hash&gt;</c>, verified by
/// SHA-256 on every start (a tampered or partial file is rewritten), and older hash folders are removed.
/// </summary>
public static class NativePayload
{
    private const string Prefix = "Payload/";
    private const string Marker = "ZeloraTuner.TelemetryHost.exe";
    private static readonly Lazy<string> Resolved = new(Resolve, LazyThreadSafetyMode.ExecutionAndPublication);

    /// <summary>Folder that holds the native files.</summary>
    public static string Directory => Resolved.Value;

    /// <summary>True when the files come from the resources embedded in a single-file build.</summary>
    public static bool IsExtracted => !string.Equals(Directory, AppContext.BaseDirectory, StringComparison.OrdinalIgnoreCase);

    private static string Resolve()
    {
        string baseDirectory = AppContext.BaseDirectory;
        Assembly assembly = typeof(NativePayload).Assembly;
        string[] all = assembly.GetManifestResourceNames();
        if (!all.Any(n => n.StartsWith(Prefix, StringComparison.Ordinal)) || File.Exists(Path.Combine(baseDirectory, Marker)))
        {
            return baseDirectory;
        }
        // Payload/<file> plus the license texts the About page already embeds (Licenses.LICENSE, Licenses.<name>.txt).
        var entries = new SortedDictionary<string, string>(StringComparer.Ordinal);   // relative path -> resource name
        foreach (string name in all)
        {
            if (RelativePath(name) is { } relative)
            {
                entries[relative] = name;
            }
        }

        var payload = new List<(string Relative, byte[] Data, byte[] Hash)>(entries.Count);
        using var combined = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        foreach ((string relative, string name) in entries)
        {
            using Stream stream = assembly.GetManifestResourceStream(name)!;
            using var buffer = new MemoryStream();
            stream.CopyTo(buffer);
            byte[] data = buffer.ToArray();
            byte[] hash = SHA256.HashData(data);
            payload.Add((relative, data, hash));
            combined.AppendData(Encoding.UTF8.GetBytes(relative));
            combined.AppendData(hash);
        }

        string binRoot = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "ZeloraTuner", "bin");
        string folderName = Convert.ToHexStringLower(combined.GetHashAndReset())[..16];
        string target = Path.Combine(binRoot, folderName);
        foreach ((string relative, byte[] data, byte[] hash) in payload)
        {
            WriteIfDifferent(Path.Combine(target, relative), data, hash);
        }
        RemoveOldVersions(binRoot, folderName);
        return target + Path.DirectorySeparatorChar;
    }

    private static string? RelativePath(string resourceName)
    {
        if (resourceName.StartsWith(Prefix, StringComparison.Ordinal))
        {
            return resourceName[Prefix.Length..].Replace('/', Path.DirectorySeparatorChar);
        }
        if (resourceName == "Licenses.LICENSE")
        {
            return "LICENSE";
        }
        if (resourceName.StartsWith("Licenses.", StringComparison.Ordinal) && resourceName.EndsWith(".txt", StringComparison.Ordinal))
        {
            return Path.Combine("licenses", resourceName["Licenses.".Length..]);
        }
        return null;
    }

    private static void WriteIfDifferent(string path, byte[] data, byte[] hash)
    {
        if (File.Exists(path))
        {
            try
            {
                using FileStream existing = File.OpenRead(path);
                if (existing.Length == data.Length && SHA256.HashData(existing).AsSpan().SequenceEqual(hash))
                {
                    return;
                }
            }
            catch (IOException)
            {
                // Locked while in use (e.g. the engine is running); rewriting below reports the real problem.
            }
        }
        System.IO.Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        string temporary = path + ".tmp";
        File.WriteAllBytes(temporary, data);
        File.Move(temporary, path, overwrite: true);
    }

    private static void RemoveOldVersions(string binRoot, string current)
    {
        foreach (string folder in System.IO.Directory.EnumerateDirectories(binRoot))
        {
            if (string.Equals(Path.GetFileName(folder), current, StringComparison.OrdinalIgnoreCase))
            {
                continue;
            }
            try
            {
                System.IO.Directory.Delete(folder, recursive: true);
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
                // Still loaded somewhere (a game holding the old hook DLL); retried on the next start.
                Trace.TraceInformation("Zelora: old payload folder kept: " + ex.Message);
            }
        }
    }
}
