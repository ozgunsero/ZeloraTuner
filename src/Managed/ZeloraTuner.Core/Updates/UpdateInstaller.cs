using System.Net;
using System.Net.Http;
using System.Security.Cryptography;

namespace ZeloraTuner.Core.Updates;

/// <summary>
/// Downloads a release executable, verifies it against SHA256SUMS.txt and swaps it in place of the
/// running executable. Windows lets a running .exe be renamed (not overwritten), so the current file
/// is moved to "&lt;name&gt;.exe.old", the new one is copied to the original path (the user's shortcut
/// or desktop file keeps working) and the backup is deleted by the next start.
/// </summary>
public static class UpdateInstaller
{
    public const string BackupSuffix = ".old";

    /// <summary>Downloads <paramref name="release"/> into <paramref name="folder"/> and returns the verified file.</summary>
    public static async Task<string> DownloadAsync(HttpClient http, ReleaseInfo release, string folder,
                                                   IProgress<double>? progress, CancellationToken cancellation)
    {
        if (release.ChecksumsUrl is null)
        {
            throw new UpdateException(UpdateError.ChecksumsMissing, $"{release.Tag} has no {UpdateFeed.ChecksumsAssetName}");
        }
        RequireSecure(release.ExeUrl);
        RequireSecure(release.ChecksumsUrl);

        string checksums;
        try
        {
            checksums = await http.GetStringAsync(release.ChecksumsUrl, cancellation).ConfigureAwait(false);
        }
        catch (HttpRequestException ex)
        {
            throw new UpdateException(UpdateError.Network, ex.Message, ex);
        }
        string expected = UpdateFeed.FindChecksum(checksums, release.ExeName)
            ?? throw new UpdateException(UpdateError.ChecksumsMissing, $"{release.ExeName} is not listed in {UpdateFeed.ChecksumsAssetName}");

        Directory.CreateDirectory(folder);
        string target = Path.Combine(folder, release.ExeName);
        string partial = target + ".part";
        try
        {
            using HttpResponseMessage response = await http.GetAsync(release.ExeUrl, HttpCompletionOption.ResponseHeadersRead, cancellation).ConfigureAwait(false);
            if (!response.IsSuccessStatusCode)
            {
                throw new UpdateException(UpdateError.BadResponse, $"HTTP {(int)response.StatusCode}");
            }
            long total = response.Content.Headers.ContentLength ?? release.ExeSize;
            using IncrementalHash hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
            long received = 0;
            await using (Stream source = await response.Content.ReadAsStreamAsync(cancellation).ConfigureAwait(false))
            await using (var file = new FileStream(partial, FileMode.Create, FileAccess.Write, FileShare.None, 81920, useAsync: true))
            {
                byte[] buffer = new byte[81920];
                int read;
                while ((read = await source.ReadAsync(buffer, cancellation).ConfigureAwait(false)) > 0)
                {
                    await file.WriteAsync(buffer.AsMemory(0, read), cancellation).ConfigureAwait(false);
                    hash.AppendData(buffer, 0, read);
                    received += read;
                    if (total > 0)
                    {
                        progress?.Report(Math.Min(1.0, (double)received / total));
                    }
                }
            }
            if (release.ExeSize > 0 && received != release.ExeSize)
            {
                throw new UpdateException(UpdateError.SizeMismatch, $"{received} of {release.ExeSize} bytes");
            }
            string actual = Convert.ToHexStringLower(hash.GetHashAndReset());
            if (!string.Equals(actual, expected, StringComparison.Ordinal))
            {
                throw new UpdateException(UpdateError.ChecksumMismatch, $"expected {expected}, got {actual}");
            }
            File.Move(partial, target, overwrite: true);
            progress?.Report(1.0);
            return target;
        }
        catch (HttpRequestException ex)
        {
            throw new UpdateException(UpdateError.Network, ex.Message, ex);
        }
        finally
        {
            TryDelete(partial);
        }
    }

    /// <summary>
    /// Replaces <paramref name="currentExecutable"/> with <paramref name="newExecutable"/>. On failure the
    /// original file is restored and an <see cref="UpdateException"/> is thrown.
    /// </summary>
    public static void Install(string currentExecutable, string newExecutable)
    {
        string folder = Path.GetDirectoryName(currentExecutable) ?? throw new UpdateException(UpdateError.InstallFailed, "no folder");
        if (!CanWrite(folder))
        {
            throw new UpdateException(UpdateError.NotWritable, folder);
        }
        string backup = currentExecutable + BackupSuffix;
        try
        {
            TryDelete(backup);
            File.Move(currentExecutable, backup);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            throw new UpdateException(UpdateError.InstallFailed, ex.Message, ex);
        }
        try
        {
            File.Copy(newExecutable, currentExecutable, overwrite: false);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            try
            {
                TryDelete(currentExecutable);
                File.Move(backup, currentExecutable);
            }
            catch (Exception restore) when (restore is IOException or UnauthorizedAccessException)
            {
                throw new UpdateException(UpdateError.InstallFailed, $"{ex.Message}; restore failed: {restore.Message}", ex);
            }
            throw new UpdateException(UpdateError.InstallFailed, ex.Message, ex);
        }
    }

    /// <summary>Deletes the backup left by the previous update and old downloads (best effort).</summary>
    public static void Cleanup(string? currentExecutable, string downloadFolder)
    {
        if (!string.IsNullOrEmpty(currentExecutable))
        {
            TryDelete(currentExecutable + BackupSuffix);
        }
        if (Directory.Exists(downloadFolder))
        {
            foreach (string file in Directory.EnumerateFiles(downloadFolder))
            {
                TryDelete(file);
            }
        }
    }

    public static bool CanWrite(string folder)
    {
        string probe = Path.Combine(folder, $".zelora-write-test-{Environment.ProcessId}");
        try
        {
            File.WriteAllBytes(probe, []);
            File.Delete(probe);
            return true;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return false;
        }
    }

    private static void RequireSecure(string url)
    {
        if (!Uri.TryCreate(url, UriKind.Absolute, out Uri? uri) ||
            !(uri.Scheme == Uri.UriSchemeHttps || (uri.Scheme == Uri.UriSchemeHttp && IPAddress.TryParse(uri.Host, out IPAddress? ip) && IPAddress.IsLoopback(ip))))
        {
            throw new UpdateException(UpdateError.InsecureUrl, url);   // plain http is accepted only for loopback test servers
        }
    }

    private static void TryDelete(string path)
    {
        try
        {
            if (File.Exists(path))
            {
                File.Delete(path);
            }
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            // still in use (old process not gone yet); removed on a later start
        }
    }
}
