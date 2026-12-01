using System.Globalization;
using System.Net;
using System.Net.Http;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace ZeloraPulse.Core.Updates;

/// <summary>A published release that can replace the running single-file executable.</summary>
public sealed record ReleaseInfo(
    Version Version,
    string Tag,
    string PageUrl,
    string Notes,
    string ExeName,
    string ExeUrl,
    long ExeSize,
    string? ChecksumsUrl);

/// <summary>Why a check, download or install did not succeed (mapped to localized texts by the hub).</summary>
public enum UpdateError
{
    Network,
    BadResponse,
    NoExecutableAsset,
    ChecksumsMissing,
    ChecksumMismatch,
    SizeMismatch,
    InsecureUrl,
    NotWritable,
    InstallFailed,
}

public sealed class UpdateException(UpdateError error, string detail, Exception? inner = null)
    : Exception(detail, inner)
{
    public UpdateError Error { get; } = error;
}

/// <summary>
/// Reads the latest release of the GitHub repository (REST API, no authentication) and picks the
/// single-file executable asset <c>ZeloraPulse-&lt;version&gt;-win-x64.exe</c> plus <c>SHA256SUMS.txt</c>.
/// Drafts and pre-releases are never offered (the "latest" endpoint excludes them).
/// </summary>
public static partial class UpdateFeed
{
    public const string Repository = "ozgunsero/ZeloraPulse";
    public const string DefaultApiBase = "https://api.github.com";
    public const string ChecksumsAssetName = "SHA256SUMS.txt";
    /// <summary>Overrides the API base URL (tests / mirrors), e.g. http://127.0.0.1:5000.</summary>
    public const string ApiOverrideVariable = "ZELORA_UPDATE_API";

    [GeneratedRegex(@"^ZeloraPulse-(\d+\.\d+\.\d+)-win-x64\.exe$", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant)]
    private static partial Regex ExeAsset();

    public static Uri LatestReleaseUri(string? apiBase = null)
    {
        string root = apiBase ?? Environment.GetEnvironmentVariable(ApiOverrideVariable) ?? DefaultApiBase;
        return new Uri($"{root.TrimEnd('/')}/repos/{Repository}/releases/latest");
    }

    /// <summary>"v1.2.3" / "1.2.3" → 1.2.3 (missing parts are 0; suffixes such as "-beta" are rejected).</summary>
    public static bool TryParseVersion(string? text, out Version version)
    {
        version = new Version(0, 0, 0);
        if (string.IsNullOrWhiteSpace(text))
        {
            return false;
        }
        string value = text.Trim();
        if (value.StartsWith('v') || value.StartsWith('V'))
        {
            value = value[1..];
        }
        int plus = value.IndexOf('+', StringComparison.Ordinal);
        if (plus >= 0)
        {
            value = value[..plus];   // build metadata (git hash) is not part of the version
        }
        if (!Version.TryParse(value, out Version? parsed))
        {
            return false;
        }
        version = new Version(parsed.Major, parsed.Minor, Math.Max(0, parsed.Build));
        return true;
    }

    /// <summary>Parses a GitHub "release" object. Returns null for drafts, pre-releases or unparseable tags.</summary>
    public static ReleaseInfo? Parse(string json)
    {
        using JsonDocument document = JsonDocument.Parse(json);
        JsonElement root = document.RootElement;
        if (root.ValueKind != JsonValueKind.Object ||
            Bool(root, "draft") || Bool(root, "prerelease") ||
            !TryParseVersion(Text(root, "tag_name"), out Version version))
        {
            return null;
        }

        string? exeName = null, exeUrl = null, sumsUrl = null;
        long exeSize = 0;
        if (root.TryGetProperty("assets", out JsonElement assets) && assets.ValueKind == JsonValueKind.Array)
        {
            foreach (JsonElement asset in assets.EnumerateArray())
            {
                string name = Text(asset, "name") ?? string.Empty;
                string? url = Text(asset, "browser_download_url");
                if (url is null)
                {
                    continue;
                }
                if (string.Equals(name, ChecksumsAssetName, StringComparison.OrdinalIgnoreCase))
                {
                    sumsUrl = url;
                }
                else if (ExeAsset().Match(name) is { Success: true } match &&
                         TryParseVersion(match.Groups[1].Value, out Version assetVersion) && assetVersion == version)
                {
                    exeName = name;
                    exeUrl = url;
                    exeSize = asset.TryGetProperty("size", out JsonElement size) && size.TryGetInt64(out long bytes) ? bytes : 0;
                }
            }
        }
        if (exeName is null || exeUrl is null)
        {
            throw new UpdateException(UpdateError.NoExecutableAsset, $"release {Text(root, "tag_name")} has no single-file executable");
        }
        return new ReleaseInfo(version, Text(root, "tag_name")!, Text(root, "html_url") ?? string.Empty,
                               Text(root, "body") ?? string.Empty, exeName, exeUrl, exeSize, sumsUrl);
    }

    /// <summary>Downloads and parses the latest release; null when the repository has no (stable) release yet.</summary>
    public static async Task<ReleaseInfo?> GetLatestAsync(HttpClient http, CancellationToken cancellation, string? apiBase = null)
    {
        Uri uri = LatestReleaseUri(apiBase);
        using var request = new HttpRequestMessage(HttpMethod.Get, uri);
        request.Headers.Accept.ParseAdd("application/vnd.github+json");
        HttpResponseMessage response;
        try
        {
            response = await http.SendAsync(request, cancellation).ConfigureAwait(false);
        }
        catch (HttpRequestException ex)
        {
            throw new UpdateException(UpdateError.Network, ex.Message, ex);
        }
        using (response)
        {
            if (response.StatusCode == HttpStatusCode.NotFound)
            {
                return null;
            }
            if (!response.IsSuccessStatusCode)
            {
                throw new UpdateException(UpdateError.BadResponse,
                    string.Create(CultureInfo.InvariantCulture, $"HTTP {(int)response.StatusCode}"));
            }
            string json = await response.Content.ReadAsStringAsync(cancellation).ConfigureAwait(false);
            try
            {
                return Parse(json);
            }
            catch (JsonException ex)
            {
                throw new UpdateException(UpdateError.BadResponse, ex.Message, ex);
            }
        }
    }

    /// <summary>Finds "&lt;hex&gt;  &lt;file&gt;" in a sha256sum-style list (case-insensitive file name, optional '*').</summary>
    public static string? FindChecksum(string checksums, string fileName)
    {
        foreach (string raw in checksums.Split('\n'))
        {
            string line = raw.Trim();
            int space = line.IndexOfAny([' ', '\t']);
            if (space != 64)
            {
                continue;
            }
            string name = line[space..].Trim().TrimStart('*');
            string hash = line[..64];
            if (string.Equals(name, fileName, StringComparison.OrdinalIgnoreCase) && hash.All(Uri.IsHexDigit))
            {
                return hash.ToLowerInvariant();
            }
        }
        return null;
    }

    /// <summary>The version this build was stamped with (AssemblyInformationalVersion, without the git hash).</summary>
    public static Version CurrentVersion(System.Reflection.Assembly assembly)
    {
        string? informational = System.Reflection.CustomAttributeExtensions
            .GetCustomAttribute<System.Reflection.AssemblyInformationalVersionAttribute>(assembly)?.InformationalVersion;
        if (TryParseVersion(informational, out Version version))
        {
            return version;
        }
        Version? plain = assembly.GetName().Version;
        return plain is null ? new Version(0, 0, 0) : new Version(plain.Major, plain.Minor, Math.Max(0, plain.Build));
    }

    private static string? Text(JsonElement element, string name) =>
        element.TryGetProperty(name, out JsonElement value) && value.ValueKind == JsonValueKind.String ? value.GetString() : null;

    private static bool Bool(JsonElement element, string name) =>
        element.TryGetProperty(name, out JsonElement value) && value.ValueKind == JsonValueKind.True;
}
