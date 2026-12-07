namespace IntelOrca.Biohazard.BioRand.RE0.BotChannel;

/// <summary>
/// Input-only gameplay contract enforced by architecture tests:
/// a gameplay bot observes snapshots and submits controller/keyboard inputs ONLY.
/// State-changing debug actions (warp, teleport, give item, set flags, HP, speed, etc.)
/// live exclusively on <see cref="BotDebugSetupClient"/> for automated test harnesses.
/// </summary>
public interface IBotGameplayContext : IDisposable, IAsyncDisposable
{
    bool IsConnected { get; }

    Task<BotAck> PingAsync(CancellationToken cancellationToken = default);

    Task<BotSnapshot> GetSnapshotAsync(CancellationToken cancellationToken = default);

    Task<BotSnapshot?> WaitNextFrameAsync(
        uint afterFrame,
        uint timeoutMs = BotProtocolConstants.DefaultWaitTimeoutMs,
        CancellationToken cancellationToken = default);

    Task<BotAck> SendInputAsync(
        BotInputCommand command,
        CancellationToken cancellationToken = default);

    Task<BotAck> ClearInputAsync(CancellationToken cancellationToken = default);
}
