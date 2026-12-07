namespace IntelOrca.Biohazard.BioRand.RE0.BotChannel;

/// <summary>
/// Gameplay bot client: strictly limited to observation and virtual input injection.
/// Never exposes warp, flag, inventory, HP, save/load, or speed mutations.
/// </summary>
public sealed class BotGameplayClient : IBotGameplayContext
{
    private readonly BotChannelTransport _transport;

    internal BotGameplayClient(BotChannelTransport transport)
    {
        _transport = transport ?? throw new ArgumentNullException(nameof(transport));
    }

    public BotGameplayClient(Stream stream, bool ownsStream = true)
        : this(new BotChannelTransport(stream, ownsStream))
    {
    }

    public BotGameplayClient(Stream readStream, Stream writeStream, bool ownsStream = true)
        : this(new BotChannelTransport(readStream, writeStream, ownsStream))
    {
    }

    public static async Task<BotGameplayClient> ConnectAsync(
        string pipeName = BotProtocolConstants.PipeName,
        int connectTimeoutMs = 5000,
        CancellationToken cancellationToken = default)
    {
        var transport = await BotChannelTransport.ConnectNamedPipeAsync(pipeName, connectTimeoutMs, cancellationToken)
            .ConfigureAwait(false);
        return new BotGameplayClient(transport);
    }

    public bool IsConnected => _transport.IsConnected;

    public Task<BotAck> PingAsync(CancellationToken cancellationToken = default)
        => _transport.PingAsync(cancellationToken);

    public Task<BotSnapshot> GetSnapshotAsync(CancellationToken cancellationToken = default)
        => _transport.GetSnapshotAsync(cancellationToken);

    public Task<BotSnapshot?> WaitNextFrameAsync(
        uint afterFrame,
        uint timeoutMs = BotProtocolConstants.DefaultWaitTimeoutMs,
        CancellationToken cancellationToken = default)
        => _transport.WaitNextFrameAsync(afterFrame, timeoutMs, cancellationToken);

    public Task<BotAck> SendInputAsync(BotInputCommand command, CancellationToken cancellationToken = default)
        => _transport.SendInputAsync(command, cancellationToken);

    public Task<BotAck> ClearInputAsync(CancellationToken cancellationToken = default)
        => _transport.ClearInputAsync(cancellationToken);

    public void Dispose() => _transport.Dispose();

    public ValueTask DisposeAsync() => _transport.DisposeAsync();
}
