using System.Buffers;
using System.Collections.Concurrent;
using System.Net;
using System.Net.Sockets;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using ZeloraTuner.Core.Benchmarks;
using ZeloraTuner.Core.Persistence;

namespace ZeloraTuner.Companion;

/// <param name="Port">TCP port; 0 = any free port (tests).</param>
/// <param name="LanAccess">false = loopback only; true = every IPv4 interface (LAN).</param>
/// <param name="Token">Access token required by /api and /ws.</param>
/// <param name="AllowControl">Allow POST /api/action (overlay / benchmark / profile hotkeys).</param>
public sealed record CompanionOptions(int Port, bool LanAccess, string Token, bool AllowControl);

/// <summary>
/// Minimal HTTP/1.1 + WebSocket (RFC 6455) server for the LAN web companion. No external
/// dependencies and no file-system access: the web UI is embedded in the assembly.
///   GET  /, /app.js, /app.css, /icon.svg     static UI (no data, no token needed)
///   GET  /api/meta                           language, strings, metric catalog       (token)
///   GET  /api/benchmarks, /api/benchmarks/id summaries / one run with chart series   (token)
///   POST /api/action  {"action": "..."}      hub actions, only when control is on   (token)
///   GET  /ws?t=token                         live telemetry push (~10 Hz)           (token)
/// Security: token compared in constant time, 10 failures / min per address -> blocked 5 min,
/// cross-origin browser requests refused, request size / time limits, no CORS.
/// </summary>
public sealed class CompanionServer : IAsyncDisposable
{
    public const int MaxClients = 16;
    private const int MaxHeaderBytes = 16 * 1024;
    private const int MaxBodyBytes = 4 * 1024;
    private const string WebSocketGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

    private readonly ICompanionHost _host;
    private readonly CompanionOptions _options;
    private readonly byte[] _token;
    private readonly ConcurrentDictionary<WebSocketClient, byte> _clients = new();
    private readonly ConcurrentDictionary<IPAddress, AuthFailures> _failures = new();
    private readonly CancellationTokenSource _stop = new();
    private TcpListener? _listener;
    private Task? _acceptLoop;

    private sealed class AuthFailures
    {
        public int Count;
        public DateTime WindowStart = DateTime.UtcNow;
        public DateTime BlockedUntil = DateTime.MinValue;
    }

    public CompanionServer(ICompanionHost host, CompanionOptions options)
    {
        if (string.IsNullOrWhiteSpace(options.Token) || options.Token.Length < 16)
        {
            throw new ArgumentException("A token of at least 16 characters is required.", nameof(options));
        }
        _host = host;
        _options = options;
        _token = Encoding.UTF8.GetBytes(options.Token);
    }

    /// <summary>Bound port (after <see cref="Start"/>).</summary>
    public int Port { get; private set; }

    public int ClientCount => _clients.Count;

    public bool IsRunning => _listener is not null;

    /// <summary>Raised (on a server thread) when the number of live clients changes.</summary>
    public event Action<int>? ClientCountChanged;

    /// <summary>Generates a URL-safe 192-bit access token.</summary>
    public static string NewToken() =>
        Convert.ToBase64String(RandomNumberGenerator.GetBytes(24)).Replace('+', '-').Replace('/', '_').TrimEnd('=');

    public void Start()
    {
        var listener = new TcpListener(_options.LanAccess ? IPAddress.Any : IPAddress.Loopback, _options.Port);
        listener.Server.SetSocketOption(SocketOptionLevel.Socket, SocketOptionName.ExclusiveAddressUse, true);
        listener.Start(32);
        _listener = listener;
        Port = ((IPEndPoint)listener.LocalEndpoint).Port;
        _acceptLoop = Task.Run(AcceptLoopAsync);
    }

    /// <summary>Pushes one UTF-8 JSON message to every live client (latest wins for slow clients).</summary>
    public void Broadcast(ReadOnlyMemory<byte> utf8Json)
    {
        foreach (WebSocketClient client in _clients.Keys)
        {
            client.Post(utf8Json);
        }
    }

    public async ValueTask DisposeAsync()
    {
        _stop.Cancel();
        _listener?.Stop();
        foreach (WebSocketClient client in _clients.Keys)
        {
            client.Close();
        }
        if (_acceptLoop is not null)
        {
            try
            {
                await _acceptLoop.ConfigureAwait(false);
            }
            catch (OperationCanceledException)
            {
                // stopping
            }
        }
        _listener = null;
        _stop.Dispose();
    }

    /// <summary>The URLs a phone / PC on the network can open (token included).</summary>
    public static IReadOnlyList<string> AccessUrls(int port, bool lanAccess, string token)
    {
        var urls = new List<string>();
        if (lanAccess)
        {
            foreach (var nic in System.Net.NetworkInformation.NetworkInterface.GetAllNetworkInterfaces())
            {
                if (nic.OperationalStatus != System.Net.NetworkInformation.OperationalStatus.Up ||
                    nic.NetworkInterfaceType == System.Net.NetworkInformation.NetworkInterfaceType.Loopback)
                {
                    continue;
                }
                foreach (var address in nic.GetIPProperties().UnicastAddresses)
                {
                    if (address.Address.AddressFamily == AddressFamily.InterNetwork)
                    {
                        urls.Add($"http://{address.Address}:{port}/#t={token}");
                    }
                }
            }
        }
        urls.Add($"http://127.0.0.1:{port}/#t={token}");
        return urls;
    }

    // ------------------------------------------------------------------ connections ---

    private async Task AcceptLoopAsync()
    {
        while (!_stop.IsCancellationRequested)
        {
            TcpClient tcp;
            try
            {
                tcp = await _listener!.AcceptTcpClientAsync(_stop.Token).ConfigureAwait(false);
            }
            catch (Exception ex) when (ex is OperationCanceledException or ObjectDisposedException or SocketException)
            {
                return;
            }
            _ = Task.Run(() => HandleConnectionAsync(tcp));
        }
    }

    private async Task HandleConnectionAsync(TcpClient tcp)
    {
        bool upgraded = false;
        try
        {
            tcp.NoDelay = true;
            NetworkStream stream = tcp.GetStream();
            var remote = ((IPEndPoint)tcp.Client.RemoteEndPoint!).Address;
            using var timeout = CancellationTokenSource.CreateLinkedTokenSource(_stop.Token);
            timeout.CancelAfter(TimeSpan.FromSeconds(10));
            HttpRequest? request = await HttpRequest.ReadAsync(stream, MaxHeaderBytes, MaxBodyBytes, timeout.Token).ConfigureAwait(false);
            if (request is null)
            {
                await WriteAsync(stream, 400, "text/plain", "bad request"u8.ToArray()).ConfigureAwait(false);
                return;
            }
            upgraded = await RouteAsync(tcp, stream, remote, request).ConfigureAwait(false);
        }
        catch (Exception ex) when (ex is IOException or OperationCanceledException or SocketException or ObjectDisposedException)
        {
            // client went away / timed out
        }
        finally
        {
            if (!upgraded)
            {
                tcp.Dispose();
            }
        }
    }

    private async Task<bool> RouteAsync(TcpClient tcp, NetworkStream stream, IPAddress remote, HttpRequest request)
    {
        string path = request.Path;
        if (request.Method == "GET" && !path.StartsWith("/api/", StringComparison.Ordinal) && path != "/ws")
        {
            string name = path == "/" ? "index.html" : path.TrimStart('/');
            byte[]? content = name.Contains('/') || name.Contains('\\') || name.Contains("..") ? null : Static(name);
            if (content is null)
            {
                await WriteAsync(stream, 404, "text/plain", "not found"u8.ToArray()).ConfigureAwait(false);
            }
            else
            {
                await WriteAsync(stream, 200, ContentType(name), content).ConfigureAwait(false);
            }
            return false;
        }

        if (IsBlocked(remote))
        {
            await WriteAsync(stream, 429, "text/plain", "too many attempts"u8.ToArray()).ConfigureAwait(false);
            return false;
        }
        if (!Authorized(request))
        {
            RecordFailure(remote);
            await WriteAsync(stream, 401, "text/plain", "unauthorized"u8.ToArray()).ConfigureAwait(false);
            return false;
        }
        if (!SameOrigin(request))
        {
            await WriteAsync(stream, 403, "text/plain", "cross-origin request refused"u8.ToArray()).ConfigureAwait(false);
            return false;
        }

        if (path == "/ws" && request.Method == "GET")
        {
            return await UpgradeAsync(tcp, stream, request).ConfigureAwait(false);
        }
        if (path == "/api/meta" && request.Method == "GET")
        {
            await WriteJsonAsync(stream, 200, WriteMeta).ConfigureAwait(false);
            return false;
        }
        if (path == "/api/benchmarks" && request.Method == "GET")
        {
            IReadOnlyList<BenchmarkRunInfo> runs = _host.ListBenchmarks();
            await WriteJsonAsync(stream, 200, w =>
            {
                w.WriteStartArray();
                foreach (BenchmarkRunInfo run in runs)
                {
                    w.WriteStartObject();
                    w.WriteString("id", run.Id);
                    w.WritePropertyName("summary");
                    JsonSerializer.Serialize(w, run.Summary, ZeloraJsonContext.Default.BenchmarkResult);
                    w.WriteEndObject();
                }
                w.WriteEndArray();
            }).ConfigureAwait(false);
            return false;
        }
        if (path.StartsWith("/api/benchmarks/", StringComparison.Ordinal) && request.Method == "GET")
        {
            string id = Uri.UnescapeDataString(path["/api/benchmarks/".Length..]);
            BenchmarkRun? run = IsSafeId(id) ? _host.LoadBenchmark(id) : null;
            if (run is null)
            {
                await WriteAsync(stream, 404, "text/plain", "not found"u8.ToArray()).ConfigureAwait(false);
            }
            else
            {
                await WriteJsonAsync(stream, 200, w => WriteRun(w, run)).ConfigureAwait(false);
            }
            return false;
        }
        if (path == "/api/action" && request.Method == "POST")
        {
            if (!_options.AllowControl)
            {
                await WriteAsync(stream, 403, "text/plain", "remote control is disabled in the hub"u8.ToArray()).ConfigureAwait(false);
                return false;
            }
            CompanionAction? action = ParseAction(request.Body);
            if (action is null)
            {
                await WriteAsync(stream, 400, "text/plain", "unknown action"u8.ToArray()).ConfigureAwait(false);
                return false;
            }
            bool ok = _host.Execute(action.Value);
            await WriteJsonAsync(stream, ok ? 200 : 409, w =>
            {
                w.WriteStartObject();
                w.WriteBoolean("ok", ok);
                w.WriteEndObject();
            }).ConfigureAwait(false);
            return false;
        }
        await WriteAsync(stream, 404, "text/plain", "not found"u8.ToArray()).ConfigureAwait(false);
        return false;
    }

    // ------------------------------------------------------------------ security ------

    private bool Authorized(HttpRequest request)
    {
        string? token = null;
        if (request.Headers.TryGetValue("Authorization", out string? auth) && auth.StartsWith("Bearer ", StringComparison.Ordinal))
        {
            token = auth[7..].Trim();
        }
        token ??= request.Query.GetValueOrDefault("t");
        if (string.IsNullOrEmpty(token))
        {
            return false;
        }
        byte[] given = Encoding.UTF8.GetBytes(token);
        return given.Length == _token.Length && CryptographicOperations.FixedTimeEquals(given, _token);
    }

    // Browsers always send Origin for WebSocket and POST: it must be this server.
    private static bool SameOrigin(HttpRequest request) =>
        !request.Headers.TryGetValue("Origin", out string? origin) ||
        (request.Headers.TryGetValue("Host", out string? host) && string.Equals(origin, "http://" + host, StringComparison.OrdinalIgnoreCase));

    private bool IsBlocked(IPAddress address) =>
        _failures.TryGetValue(address, out AuthFailures? f) && f.BlockedUntil > DateTime.UtcNow;

    private void RecordFailure(IPAddress address)
    {
        AuthFailures f = _failures.GetOrAdd(address, _ => new AuthFailures());
        lock (f)
        {
            DateTime now = DateTime.UtcNow;
            if (now - f.WindowStart > TimeSpan.FromMinutes(1))
            {
                f.WindowStart = now;
                f.Count = 0;
            }
            if (++f.Count >= 10)
            {
                f.BlockedUntil = now.AddMinutes(5);
            }
        }
    }

    private static bool IsSafeId(string id) =>
        id.Length is > 0 and <= 200 && id.All(c => char.IsAsciiLetterOrDigit(c) || c is '-' or '_');

    private static CompanionAction? ParseAction(byte[] body)
    {
        try
        {
            using JsonDocument doc = JsonDocument.Parse(body);
            return doc.RootElement.TryGetProperty("action", out JsonElement a) && Enum.TryParse(a.GetString(), ignoreCase: true, out CompanionAction action) &&
                   Enum.IsDefined(action)
                ? action
                : null;
        }
        catch (JsonException)
        {
            return null;
        }
    }

    // ------------------------------------------------------------------ payloads ------

    private void WriteMeta(Utf8JsonWriter w)
    {
        (string language, IReadOnlyDictionary<string, string> strings) = _host.GetStrings();
        w.WriteStartObject();
        w.WriteString("version", Assembly.GetExecutingAssembly().GetName().Version?.ToString(3) ?? "0");
        w.WriteString("language", language);
        w.WriteBoolean("control", _options.AllowControl);
        w.WriteStartObject("strings");
        foreach ((string key, string value) in strings)
        {
            w.WriteString(key, value);
        }
        w.WriteEndObject();
        w.WritePropertyName("metrics");
        _host.WriteMeta(w);
        w.WriteEndObject();
    }

    /// <summary>Summary + chart-ready series (downsampled), small enough for a phone.</summary>
    public static void WriteRun(Utf8JsonWriter w, BenchmarkRun run)
    {
        w.WriteStartObject();
        w.WriteString("id", run.Info.Id);
        w.WritePropertyName("summary");
        JsonSerializer.Serialize(w, run.Info.Summary, ZeloraJsonContext.Default.BenchmarkResult);
        int n = run.FrameTimeMs.Length;
        Envelope[] env = BenchmarkAnalyzer.Downsample(run.FrameTimeMs, 500);
        w.WriteStartObject("frameTime");
        WriteArray(w, "t", env.Select((_, b) => n == 0 ? 0f : run.TimeMs[Math.Clamp((int)(((long)b * n + (long)(b + 1) * n) / (2L * env.Length)), 0, n - 1)] / 1000f));
        WriteArray(w, "mean", env.Select(e => e.Mean));
        WriteArray(w, "min", env.Select(e => e.Min));
        WriteArray(w, "max", env.Select(e => e.Max));
        w.WriteEndObject();
        double[] curve = BenchmarkAnalyzer.PercentileCurve(run.FrameTimeMs, 0.5);
        WriteArray(w, "percentile", curve.Take(Math.Max(0, curve.Length - 1)).Select(v => (float)v));  // 0..99.5 %
        WriteArray(w, "fps", BenchmarkAnalyzer.FpsTimeline(run.TimeMs, 1000));
        w.WriteEndObject();
    }

    private static void WriteArray(Utf8JsonWriter w, string name, IEnumerable<float> values)
    {
        w.WriteStartArray(name);
        foreach (float v in values)
        {
            if (float.IsFinite(v))
            {
                w.WriteNumberValue(Math.Round(v, 3));
            }
            else
            {
                w.WriteNullValue();
            }
        }
        w.WriteEndArray();
    }

    // ------------------------------------------------------------------ HTTP output ---

    private static byte[]? Static(string name)
    {
        using Stream? s = typeof(CompanionServer).Assembly.GetManifestResourceStream("wwwroot/" + name);
        if (s is null)
        {
            return null;
        }
        using var ms = new MemoryStream();
        s.CopyTo(ms);
        return ms.ToArray();
    }

    private static string ContentType(string name) => Path.GetExtension(name) switch
    {
        ".html" => "text/html; charset=utf-8",
        ".js" => "text/javascript; charset=utf-8",
        ".css" => "text/css; charset=utf-8",
        ".svg" => "image/svg+xml",
        _ => "application/octet-stream",
    };

    private static async Task WriteJsonAsync(NetworkStream stream, int status, Action<Utf8JsonWriter> write)
    {
        var buffer = new ArrayBufferWriter<byte>(4096);
        using (var writer = new Utf8JsonWriter(buffer))
        {
            write(writer);
        }
        await WriteAsync(stream, status, "application/json; charset=utf-8", buffer.WrittenMemory).ConfigureAwait(false);
    }

    private static async Task WriteAsync(NetworkStream stream, int status, string contentType, ReadOnlyMemory<byte> body)
    {
        string reason = status switch
        {
            200 => "OK", 400 => "Bad Request", 401 => "Unauthorized", 403 => "Forbidden", 404 => "Not Found",
            409 => "Conflict", 429 => "Too Many Requests", 503 => "Service Unavailable", _ => "Error",
        };
        string head =
            $"HTTP/1.1 {status} {reason}\r\nContent-Type: {contentType}\r\nContent-Length: {body.Length}\r\nConnection: close\r\n" +
            "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\n" +
            "Content-Security-Policy: default-src 'self'; connect-src 'self' ws: ; img-src 'self' data:; style-src 'self'; script-src 'self'; frame-ancestors 'none'\r\n\r\n";
        await stream.WriteAsync(Encoding.ASCII.GetBytes(head)).ConfigureAwait(false);
        await stream.WriteAsync(body).ConfigureAwait(false);
    }

    // ------------------------------------------------------------------ WebSocket -----

    private async Task<bool> UpgradeAsync(TcpClient tcp, NetworkStream stream, HttpRequest request)
    {
        if (!request.Headers.TryGetValue("Upgrade", out string? upgrade) || !upgrade.Equals("websocket", StringComparison.OrdinalIgnoreCase) ||
            !request.Headers.TryGetValue("Sec-WebSocket-Key", out string? key))
        {
            await WriteAsync(stream, 400, "text/plain", "websocket upgrade expected"u8.ToArray()).ConfigureAwait(false);
            return false;
        }
        if (_clients.Count >= MaxClients)
        {
            await WriteAsync(stream, 503, "text/plain", "too many clients"u8.ToArray()).ConfigureAwait(false);
            return false;
        }
        string accept = Convert.ToBase64String(SHA1.HashData(Encoding.ASCII.GetBytes(key.Trim() + WebSocketGuid)));
        string head = $"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {accept}\r\n\r\n";
        await stream.WriteAsync(Encoding.ASCII.GetBytes(head)).ConfigureAwait(false);

        var client = new WebSocketClient(tcp, stream);
        _clients[client] = 0;
        ClientCountChanged?.Invoke(_clients.Count);
        _ = Task.Run(async () =>
        {
            try
            {
                await client.ReceiveLoopAsync(_stop.Token).ConfigureAwait(false);
            }
            finally
            {
                _clients.TryRemove(client, out _);
                client.Close();
                ClientCountChanged?.Invoke(_clients.Count);
            }
        });
        return true;
    }
}
