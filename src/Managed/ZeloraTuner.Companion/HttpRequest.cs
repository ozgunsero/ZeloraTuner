using System.Net.Sockets;
using System.Text;

namespace ZeloraTuner.Companion;

/// <summary>One parsed HTTP/1.1 request (request line, headers, small body).</summary>
internal sealed class HttpRequest
{
    public required string Method { get; init; }
    public required string Path { get; init; }
    public required Dictionary<string, string> Query { get; init; }
    public required Dictionary<string, string> Headers { get; init; }
    public required byte[] Body { get; init; }

    /// <summary>Reads one request; null when it is malformed or exceeds the limits.</summary>
    public static async Task<HttpRequest?> ReadAsync(NetworkStream stream, int maxHeaderBytes, int maxBodyBytes, CancellationToken token)
    {
        var buffer = new byte[maxHeaderBytes];
        int used = 0;
        int headerEnd = -1;
        while (headerEnd < 0)
        {
            if (used == buffer.Length)
            {
                return null;
            }
            int read = await stream.ReadAsync(buffer.AsMemory(used), token).ConfigureAwait(false);
            if (read == 0)
            {
                return null;
            }
            used += read;
            headerEnd = buffer.AsSpan(0, used).IndexOf("\r\n\r\n"u8);
        }
        string head = Encoding.ASCII.GetString(buffer, 0, headerEnd);
        string[] lines = head.Split("\r\n");
        string[] requestLine = lines[0].Split(' ');
        if (requestLine.Length != 3 || !requestLine[2].StartsWith("HTTP/1.", StringComparison.Ordinal) || requestLine[1].Length == 0 || requestLine[1][0] != '/')
        {
            return null;
        }
        var headers = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        for (int i = 1; i < lines.Length; i++)
        {
            int colon = lines[i].IndexOf(':');
            if (colon <= 0)
            {
                return null;
            }
            headers[lines[i][..colon].Trim()] = lines[i][(colon + 1)..].Trim();
        }

        int contentLength = 0;
        if (headers.TryGetValue("Content-Length", out string? lengthText) && (!int.TryParse(lengthText, out contentLength) || contentLength < 0 || contentLength > maxBodyBytes))
        {
            return null;
        }
        if (headers.ContainsKey("Transfer-Encoding"))
        {
            return null;  // chunked bodies are not needed by the companion
        }
        var body = new byte[contentLength];
        int alreadyRead = Math.Min(contentLength, used - (headerEnd + 4));
        Array.Copy(buffer, headerEnd + 4, body, 0, alreadyRead);
        while (alreadyRead < contentLength)
        {
            int read = await stream.ReadAsync(body.AsMemory(alreadyRead), token).ConfigureAwait(false);
            if (read == 0)
            {
                return null;
            }
            alreadyRead += read;
        }

        string target = requestLine[1];
        int q = target.IndexOf('?');
        string path = q < 0 ? target : target[..q];
        var query = new Dictionary<string, string>(StringComparer.Ordinal);
        if (q >= 0)
        {
            foreach (string pair in target[(q + 1)..].Split('&', StringSplitOptions.RemoveEmptyEntries))
            {
                int eq = pair.IndexOf('=');
                string name = Uri.UnescapeDataString(eq < 0 ? pair : pair[..eq]);
                query[name] = eq < 0 ? string.Empty : Uri.UnescapeDataString(pair[(eq + 1)..].Replace('+', ' '));
            }
        }
        return new HttpRequest { Method = requestLine[0], Path = path, Query = query, Headers = headers, Body = body };
    }
}
