using System.IO.Pipes;
using System.Runtime.CompilerServices;

namespace IntelOrca.Biohazard.BioRand.RE0.BotChannel;

public sealed class BotChannelException : Exception
{
    public BotStatus Status { get; }

    public BotChannelException(BotStatus status, string message)
        : base(message)
    {
        Status = status;
    }
}

internal sealed class BotChannelTransport : IDisposable, IAsyncDisposable
{
    private readonly Stream _readStream;
    private readonly Stream _writeStream;
    private readonly bool _ownsStream;
    private readonly SemaphoreSlim _ioLock = new(1, 1);
    private uint _nextSeq = 1;
    private bool _disposed;

    public BotChannelTransport(Stream stream, bool ownsStream = true)
        : this(stream, stream, ownsStream)
    {
    }

    public BotChannelTransport(Stream readStream, Stream writeStream, bool ownsStream = true)
    {
        _readStream = readStream ?? throw new ArgumentNullException(nameof(readStream));
        _writeStream = writeStream ?? throw new ArgumentNullException(nameof(writeStream));
        _ownsStream = ownsStream;
    }

    public bool IsConnected => !_disposed;

    public static async Task<BotChannelTransport> ConnectNamedPipeAsync(
        string pipeName = BotProtocolConstants.PipeName,
        int connectTimeoutMs = 5000,
        CancellationToken cancellationToken = default)
    {
        var pipe = new NamedPipeClientStream(
            ".",
            pipeName,
            PipeDirection.InOut,
            PipeOptions.Asynchronous);
        try
        {
            await pipe.ConnectAsync(connectTimeoutMs, cancellationToken).ConfigureAwait(false);
            return new BotChannelTransport(pipe, ownsStream: true);
        }
        catch
        {
            await pipe.DisposeAsync().ConfigureAwait(false);
            throw;
        }
    }

    public async Task<BotAck> PingAsync(CancellationToken cancellationToken = default)
    {
        return await SendForAckAsync(BotMessageType.Ping, ReadOnlyMemory<byte>.Empty, cancellationToken)
            .ConfigureAwait(false);
    }

    public async Task<BotSnapshot> GetSnapshotAsync(CancellationToken cancellationToken = default)
    {
        var (replyHeader, replyPayload) = await RoundTripAsync(
            BotMessageType.GetSnapshot,
            ReadOnlyMemory<byte>.Empty,
            cancellationToken).ConfigureAwait(false);

        return ParseSnapshotReply(replyHeader, replyPayload);
    }

    public async Task<BotSnapshot?> WaitNextFrameAsync(
        uint afterFrame,
        uint timeoutMs = BotProtocolConstants.DefaultWaitTimeoutMs,
        CancellationToken cancellationToken = default)
    {
        var req = new BotSnapshotRequest
        {
            AfterFrame = afterFrame,
            TimeoutMs = timeoutMs,
        };
        var payload = BotMarshal.ToBytes(in req);
        var (replyHeader, replyPayload) = await RoundTripAsync(
            BotMessageType.WaitNextFrame,
            payload,
            cancellationToken).ConfigureAwait(false);

        if (replyHeader.Type == BotMessageType.SnapshotReply)
            return ParseSnapshotReply(replyHeader, replyPayload);

        var ack = ParseAckReply(replyHeader, replyPayload);
        if (ack.Status == BotStatus.Timeout)
            return null;

        throw new BotChannelException(ack.Status, ack.GetMessage());
    }

    public async Task<BotAck> SendInputAsync(
        BotInputCommand command,
        CancellationToken cancellationToken = default)
    {
        var payload = BotMarshal.ToBytes(in command);
        return await SendForAckAsync(BotMessageType.SetInput, payload, cancellationToken)
            .ConfigureAwait(false);
    }

    public async Task<BotAck> ClearInputAsync(CancellationToken cancellationToken = default)
    {
        return await SendForAckAsync(BotMessageType.ClearInput, ReadOnlyMemory<byte>.Empty, cancellationToken)
            .ConfigureAwait(false);
    }

    public async Task<BotAck> SendDebugActionAsync(
        BotDebugAction action,
        CancellationToken cancellationToken = default)
    {
        var payload = BotMarshal.ToBytes(in action);
        return await SendForAckAsync(BotMessageType.DebugAction, payload, cancellationToken)
            .ConfigureAwait(false);
    }

    private async Task<BotAck> SendForAckAsync(
        BotMessageType type,
        ReadOnlyMemory<byte> payload,
        CancellationToken cancellationToken)
    {
        var (replyHeader, replyPayload) = await RoundTripAsync(type, payload, cancellationToken)
            .ConfigureAwait(false);
        return ParseAckReply(replyHeader, replyPayload);
    }

    private async Task<(BotMessageHeader Header, byte[] Payload)> RoundTripAsync(
        BotMessageType type,
        ReadOnlyMemory<byte> payload,
        CancellationToken cancellationToken)
    {
        ObjectDisposedException.ThrowIf(_disposed, this);
        await _ioLock.WaitAsync(cancellationToken).ConfigureAwait(false);
        try
        {
            ObjectDisposedException.ThrowIf(_disposed, this);
            uint seq = _nextSeq++;
            var header = new BotMessageHeader
            {
                Magic = BotProtocolConstants.Magic,
                Version = BotProtocolConstants.ProtocolVersion,
                Type = type,
                Seq = seq,
                PayloadSize = (uint)payload.Length,
            };
            var headerBytes = BotMarshal.ToBytes(in header);
            await _writeStream.WriteAsync(headerBytes, cancellationToken).ConfigureAwait(false);
            if (!payload.IsEmpty)
                await _writeStream.WriteAsync(payload, cancellationToken).ConfigureAwait(false);
            await _writeStream.FlushAsync(cancellationToken).ConfigureAwait(false);

            var replyHeaderBuf = new byte[UnsafeSizeOfHeader()];
            await ReadExactAsync(_readStream, replyHeaderBuf, cancellationToken).ConfigureAwait(false);
            var replyHeader = BotMarshal.FromBytes<BotMessageHeader>(replyHeaderBuf);
            if (replyHeader.Magic != BotProtocolConstants.Magic ||
                replyHeader.Version != BotProtocolConstants.ProtocolVersion)
            {
                throw new BotChannelException(
                    BotStatus.InvalidRequest,
                    $"Invalid reply header magic=0x{replyHeader.Magic:X8} version={replyHeader.Version}.");
            }
            if (replyHeader.PayloadSize > 1024 * 1024)
            {
                throw new BotChannelException(
                    BotStatus.InvalidRequest,
                    $"Reply payload size {replyHeader.PayloadSize} exceeds limit.");
            }

            var replyPayload = replyHeader.PayloadSize > 0
                ? new byte[replyHeader.PayloadSize]
                : Array.Empty<byte>();
            if (replyPayload.Length > 0)
                await ReadExactAsync(_readStream, replyPayload, cancellationToken).ConfigureAwait(false);

            return (replyHeader, replyPayload);
        }
        finally
        {
            _ioLock.Release();
        }
    }

    private static BotSnapshot ParseSnapshotReply(BotMessageHeader header, byte[] payload)
    {
        if (header.Type == BotMessageType.ErrorReply)
        {
            var err = ParseAckReply(header, payload);
            throw new BotChannelException(err.Status, err.GetMessage());
        }
        if (header.Type != BotMessageType.SnapshotReply || payload.Length < BotProtocolConstants.LegacySnapshotSize)
        {
            throw new BotChannelException(
                BotStatus.InvalidRequest,
                $"Unexpected snapshot reply type={header.Type} size={payload.Length}.");
        }
        // Fields are only ever appended: read the prefix this client knows, zero-fill what an older loader
        // does not send (Title.Screen = None). Zero would read as title state 0 (Intro), cursor 0 and
        // difficulty 0 (Easy), so those three are set to their "unknown" value, -1.
        int size = UnsafeSizeOfSnapshot();
        bool padded = payload.Length < size;
        if (padded)
        {
            var copy = new byte[size];
            payload.CopyTo(copy, 0);
            payload = copy;
        }
        var snapshot = BotMarshal.FromBytes<BotSnapshot>(payload);
        if (padded)
        {
            snapshot.Title.State = -1;
            snapshot.Title.Cursor = -1;
            snapshot.Title.Difficulty = -1;
        }
        return snapshot;
    }

    private static BotAck ParseAckReply(BotMessageHeader header, byte[] payload)
    {
        if ((header.Type != BotMessageType.AckReply && header.Type != BotMessageType.ErrorReply) ||
            payload.Length != UnsafeSizeOfAck())
        {
            throw new BotChannelException(
                BotStatus.InvalidRequest,
                $"Unexpected ack reply type={header.Type} size={payload.Length}.");
        }
        var ack = BotMarshal.FromBytes<BotAck>(payload);
        if (header.Type == BotMessageType.ErrorReply || ack.Status < BotStatus.Ok)
            throw new BotChannelException(ack.Status, ack.GetMessage());
        return ack;
    }

    private static async Task ReadExactAsync(Stream stream, byte[] buffer, CancellationToken cancellationToken)
    {
        int offset = 0;
        while (offset < buffer.Length)
        {
            int n = await stream.ReadAsync(buffer.AsMemory(offset), cancellationToken).ConfigureAwait(false);
            if (n <= 0)
                throw new EndOfStreamException("Bot pipe closed before the full message was received.");
            offset += n;
        }
    }

    private static unsafe int UnsafeSizeOfHeader() => sizeof(BotMessageHeader);
    private static unsafe int UnsafeSizeOfAck() => sizeof(BotAck);
    private static unsafe int UnsafeSizeOfSnapshot() => sizeof(BotSnapshot);

    public void Dispose()
    {
        if (_disposed)
            return;
        _disposed = true;
        if (_ownsStream)
        {
            _readStream.Dispose();
            if (!ReferenceEquals(_writeStream, _readStream))
                _writeStream.Dispose();
        }
        _ioLock.Dispose();
    }

    public async ValueTask DisposeAsync()
    {
        if (_disposed)
            return;
        _disposed = true;
        if (_ownsStream)
        {
            await _readStream.DisposeAsync().ConfigureAwait(false);
            if (!ReferenceEquals(_writeStream, _readStream))
                await _writeStream.DisposeAsync().ConfigureAwait(false);
        }
        _ioLock.Dispose();
    }
}
