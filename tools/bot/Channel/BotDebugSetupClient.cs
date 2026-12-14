namespace IntelOrca.Biohazard.BioRand.RE0.BotChannel;

/// <summary>
/// Test-setup client for automated regression harnesses only. Intentionally separate from
/// <see cref="IBotGameplayContext"/> / <see cref="BotGameplayClient"/> so gameplay bots cannot mutate state.
/// </summary>
public sealed class BotDebugSetupClient : IDisposable, IAsyncDisposable
{
    private readonly BotChannelTransport _transport;

    internal BotDebugSetupClient(BotChannelTransport transport)
    {
        _transport = transport ?? throw new ArgumentNullException(nameof(transport));
    }

    public BotDebugSetupClient(Stream stream, bool ownsStream = true)
        : this(new BotChannelTransport(stream, ownsStream))
    {
    }

    public BotDebugSetupClient(Stream readStream, Stream writeStream, bool ownsStream = true)
        : this(new BotChannelTransport(readStream, writeStream, ownsStream))
    {
    }

    public static async Task<BotDebugSetupClient> ConnectAsync(
        string pipeName = BotProtocolConstants.PipeName,
        int connectTimeoutMs = 5000,
        CancellationToken cancellationToken = default)
    {
        var transport = await BotChannelTransport.ConnectNamedPipeAsync(pipeName, connectTimeoutMs, cancellationToken)
            .ConfigureAwait(false);
        return new BotDebugSetupClient(transport);
    }

    public Task<BotAck> PingAsync(CancellationToken cancellationToken = default)
        => _transport.PingAsync(cancellationToken);

    public Task<BotSnapshot> GetSnapshotAsync(CancellationToken cancellationToken = default)
        => _transport.GetSnapshotAsync(cancellationToken);

    public Task<BotAck> SendActionAsync(BotDebugAction action, CancellationToken cancellationToken = default)
        => _transport.SendDebugActionAsync(action, cancellationToken);

    public Task<BotAck> WarpRoomAsync(int roomId, int entryIndex = 0, CancellationToken cancellationToken = default)
        => SendActionAsync(new BotDebugAction
        {
            Kind = BotDebugActionKind.WarpRoom,
            I0 = roomId,
            I1 = entryIndex,
        }, cancellationToken);

    /// <summary>
    /// Writes raw world coordinates directly to the player unit (<c>cUnit + 0x40</c>) with no floor
    /// height or collision snapping. Callers must supply a valid walkable floor position so the
    /// character does not fall through room geometry.
    /// </summary>
    public Task<BotAck> TeleportAsync(
        float x,
        float y,
        float z,
        float? yawRadians = null,
        int charIndex = -1,
        CancellationToken cancellationToken = default)
        => SendActionAsync(new BotDebugAction
        {
            Kind = BotDebugActionKind.Teleport,
            Flags = yawRadians.HasValue ? BotDebugActionFlags.TeleportSetYaw : BotDebugActionFlags.None,
            I0 = charIndex,
            F0 = x,
            F1 = y,
            F2 = z,
            F3 = yawRadians ?? 0f,
        }, cancellationToken);

    public Task<BotAck> GiveItemAsync(
        int itemId,
        int count = 1,
        int charIndex = -1,
        CancellationToken cancellationToken = default)
        => SendActionAsync(new BotDebugAction
        {
            Kind = BotDebugActionKind.GiveItem,
            I0 = itemId,
            I1 = count,
            I2 = charIndex,
        }, cancellationToken);

    public Task<BotAck> SetBagSlotAsync(
        int charIndex,
        int slot,
        int itemId,
        int count,
        CancellationToken cancellationToken = default)
        => SendActionAsync(new BotDebugAction
        {
            Kind = BotDebugActionKind.SetBagSlot,
            I0 = charIndex,
            I1 = slot,
            I2 = itemId,
            I3 = count,
        }, cancellationToken);

    public Task<BotAck> EquipSlotAsync(
        int charIndex,
        int slot,
        CancellationToken cancellationToken = default)
        => SendActionAsync(new BotDebugAction
        {
            Kind = BotDebugActionKind.EquipSlot,
            I0 = charIndex,
            I1 = slot,
        }, cancellationToken);

    public Task<BotAck> ClearBagAsync(int charIndex = -1, CancellationToken cancellationToken = default)
        => SendActionAsync(new BotDebugAction
        {
            Kind = BotDebugActionKind.ClearBag,
            I0 = charIndex,
        }, cancellationToken);

    public Task<BotAck> SetFlagAsync(
        int flagId,
        bool value,
        CancellationToken cancellationToken = default)
        => SendActionAsync(new BotDebugAction
        {
            Kind = BotDebugActionKind.SetFlag,
            I0 = flagId,
            I1 = value ? 1 : 0,
        }, cancellationToken);

    public Task<BotAck> SaveSlotAsync(int slot, CancellationToken cancellationToken = default)
        => SendActionAsync(new BotDebugAction
        {
            Kind = BotDebugActionKind.SaveSlot,
            I0 = slot,
        }, cancellationToken);

    public Task<BotAck> LoadSlotAsync(int slot, CancellationToken cancellationToken = default)
        => SendActionAsync(new BotDebugAction
        {
            Kind = BotDebugActionKind.LoadSlot,
            I0 = slot,
        }, cancellationToken);

    public Task<BotAck> SwitchCharacterAsync(
        int targetChar = -1,
        CancellationToken cancellationToken = default)
        => SendActionAsync(new BotDebugAction
        {
            Kind = BotDebugActionKind.SwitchCharacter,
            I0 = targetChar,
        }, cancellationToken);

    public Task<BotAck> SetHpAsync(
        int hp,
        int charIndex = -1,
        CancellationToken cancellationToken = default)
        => SendActionAsync(new BotDebugAction
        {
            Kind = BotDebugActionKind.SetHp,
            I0 = charIndex,
            I1 = hp,
        }, cancellationToken);

    public Task<BotAck> SetInvincibleAsync(bool enabled, CancellationToken cancellationToken = default)
        => SendActionAsync(new BotDebugAction
        {
            Kind = BotDebugActionKind.SetInvincible,
            I0 = enabled ? 1 : 0,
        }, cancellationToken);

    public Task<BotAck> SetTeamModeAsync(bool follow, CancellationToken cancellationToken = default)
        => SendActionAsync(new BotDebugAction
        {
            Kind = BotDebugActionKind.SetTeamMode,
            I0 = follow ? 1 : 0,
        }, cancellationToken);

    public Task<BotAck> SetSpeedMultiplierAsync(
        float speed,
        CancellationToken cancellationToken = default)
        => SendActionAsync(new BotDebugAction
        {
            Kind = BotDebugActionKind.SetSpeedMultiplier,
            F0 = speed,
        }, cancellationToken);

    /// <summary>Opens the item box screen, as a typewriter does (a seed with an item box, room playable).</summary>
    public Task<BotAck> OpenItemBoxAsync(CancellationToken cancellationToken = default)
        => SendActionAsync(new BotDebugAction { Kind = BotDebugActionKind.OpenItemBox }, cancellationToken);

    /// <summary>
    /// Starts a new game from the title main menu or difficulty menu (Title.State 0x20 or 0x22), as the
    /// title's New Game confirmation does. Rejected on other screens; the result shows in Title.NewGameResult.
    /// </summary>
    public Task<BotAck> NewGameAsync(
        BotDifficulty difficulty = BotDifficulty.Normal,
        BotNewGameFlags flags = BotNewGameFlags.None,
        CancellationToken cancellationToken = default)
        => SendActionAsync(new BotDebugAction
        {
            Kind = BotDebugActionKind.NewGame,
            I0 = (int)difficulty,
            I1 = (int)flags,
        }, cancellationToken);

    /// <summary>Taps Esc once while the logos, the title movie, a movie or a skippable event play; rejected otherwise.</summary>
    public Task<BotAck> SkipMovieAsync(CancellationToken cancellationToken = default)
        => SendActionAsync(new BotDebugAction { Kind = BotDebugActionKind.SkipMovie }, cancellationToken);

    public void Dispose() => _transport.Dispose();

    public ValueTask DisposeAsync() => _transport.DisposeAsync();
}
