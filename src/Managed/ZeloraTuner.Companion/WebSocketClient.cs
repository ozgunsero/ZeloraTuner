using System.Buffers.Binary;
using System.Net.Sockets;

namespace ZeloraTuner.Companion;

/// <summary>
/// Server side of one RFC 6455 connection. Sends unmasked text frames; reads (masked) client
/// frames only to answer ping / close. A slow client never blocks the hub: only the most recent
/// pending message is kept (live telemetry is a stream of snapshots, older ones are stale).
/// </summary>
internal sealed class WebSocketClient
{
    private const int MaxClientFrame = 4096;
    private readonly TcpClient _tcp;
    private readonly NetworkStream _stream;
    private readonly SemaphoreSlim _sendLock = new(1, 1);
    private readonly object _pendingLock = new();
    private ReadOnlyMemory<byte> _pending;
    private bool _hasPending;
    private bool _sending;
    private volatile bool _closed;

    public WebSocketClient(TcpClient tcp, NetworkStream stream)
    {
        _tcp = tcp;
        _stream = stream;
    }

    /// <summary>Queues a text message (replaces an unsent one).</summary>
    public void Post(ReadOnlyMemory<byte> utf8)
    {
        if (_closed)
        {
            return;
        }
        lock (_pendingLock)
        {
            _pending = utf8;
            _hasPending = true;
            if (_sending)
            {
                return;
            }
            _sending = true;
        }
        _ = Task.Run(DrainAsync);
    }

    private async Task DrainAsync()
    {
        while (true)
        {
            ReadOnlyMemory<byte> message;
            lock (_pendingLock)
            {
                if (!_hasPending || _closed)
                {
                    _sending = false;
                    return;
                }
                message = _pending;
                _hasPending = false;
            }
            try
            {
                await SendFrameAsync(0x1, message).ConfigureAwait(false);
            }
            catch (Exception ex) when (ex is IOException or ObjectDisposedException or SocketException)
            {
                Close();
                lock (_pendingLock)
                {
                    _sending = false;
                }
                return;
            }
        }
    }

    private async Task SendFrameAsync(byte opcode, ReadOnlyMemory<byte> payload)
    {
        var header = new byte[10];
        header[0] = (byte)(0x80 | opcode);
        int headerLength;
        if (payload.Length < 126)
        {
            header[1] = (byte)payload.Length;
            headerLength = 2;
        }
        else if (payload.Length <= ushort.MaxValue)
        {
            header[1] = 126;
            BinaryPrimitives.WriteUInt16BigEndian(header.AsSpan(2), (ushort)payload.Length);
            headerLength = 4;
        }
        else
        {
            header[1] = 127;
            BinaryPrimitives.WriteUInt64BigEndian(header.AsSpan(2), (ulong)payload.Length);
            headerLength = 10;
        }
        await _sendLock.WaitAsync().ConfigureAwait(false);
        try
        {
            await _stream.WriteAsync(header.AsMemory(0, headerLength)).ConfigureAwait(false);
            await _stream.WriteAsync(payload).ConfigureAwait(false);
        }
        finally
        {
            _sendLock.Release();
        }
    }

    /// <summary>Reads client frames until close / error. Answers ping, ignores text.</summary>
    public async Task ReceiveLoopAsync(CancellationToken token)
    {
        var header = new byte[14];
        var payload = new byte[MaxClientFrame];
        try
        {
            while (!_closed && !token.IsCancellationRequested)
            {
                if (!await ReadExactAsync(header.AsMemory(0, 2), token).ConfigureAwait(false))
                {
                    return;
                }
                int opcode = header[0] & 0x0F;
                bool masked = (header[1] & 0x80) != 0;
                long length = header[1] & 0x7F;
                if (length == 126)
                {
                    if (!await ReadExactAsync(header.AsMemory(2, 2), token).ConfigureAwait(false)) return;
                    length = BinaryPrimitives.ReadUInt16BigEndian(header.AsSpan(2));
                }
                else if (length == 127)
                {
                    if (!await ReadExactAsync(header.AsMemory(2, 8), token).ConfigureAwait(false)) return;
                    length = (long)BinaryPrimitives.ReadUInt64BigEndian(header.AsSpan(2));
                }
                if (!masked || length > MaxClientFrame)
                {
                    await SendFrameAsync(0x8, new byte[] { 0x03, 0xF1 }).ConfigureAwait(false);  // 1009: message too big / protocol error
                    return;
                }
                var mask = new byte[4];
                if (!await ReadExactAsync(mask, token).ConfigureAwait(false) || !await ReadExactAsync(payload.AsMemory(0, (int)length), token).ConfigureAwait(false))
                {
                    return;
                }
                for (int i = 0; i < length; i++)
                {
                    payload[i] ^= mask[i & 3];
                }
                switch (opcode)
                {
                    case 0x8:
                        await SendFrameAsync(0x8, payload.AsMemory(0, (int)Math.Min(length, 2))).ConfigureAwait(false);
                        return;
                    case 0x9:
                        await SendFrameAsync(0xA, payload.AsMemory(0, (int)length).ToArray()).ConfigureAwait(false);
                        break;
                }
            }
        }
        catch (Exception ex) when (ex is IOException or ObjectDisposedException or SocketException or OperationCanceledException)
        {
            // connection gone
        }
    }

    private async Task<bool> ReadExactAsync(Memory<byte> target, CancellationToken token)
    {
        int done = 0;
        while (done < target.Length)
        {
            int read = await _stream.ReadAsync(target[done..], token).ConfigureAwait(false);
            if (read == 0)
            {
                return false;
            }
            done += read;
        }
        return true;
    }

    public void Close()
    {
        if (_closed)
        {
            return;
        }
        _closed = true;
        try
        {
            _tcp.Dispose();
        }
        catch (ObjectDisposedException)
        {
            // already closed
        }
    }
}
