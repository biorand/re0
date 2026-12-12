using System.IO.Pipes;
using System.Numerics;
using IntelOrca.Biohazard.BioRand.RE0.BotChannel;

namespace IntelOrca.Biohazard.BioRand.RE0.Bot;

public interface IBotGame
{
    Task<BotSnapshot> GetSnapshotAsync(CancellationToken cancellationToken = default);

    Task<BotSnapshot?> WaitFrameAsync(uint afterFrame, uint timeoutMs, CancellationToken cancellationToken = default);

    Task PressAsync(BotKeys keys, int frames, CancellationToken cancellationToken = default);

    Task ReleaseAsync(CancellationToken cancellationToken = default);

    Task WarpAsync(int roomId, int entry, CancellationToken cancellationToken = default);

    Task TeleportAsync(Vector3 stagePosition, float yawRad, CancellationToken cancellationToken = default);

    Task SetInvincibleAsync(bool enabled, CancellationToken cancellationToken = default);

    Task ClearBagAsync(CancellationToken cancellationToken = default);

    Task GiveItemAsync(int itemId, int count, CancellationToken cancellationToken = default);

    /// <summary>Takes control of a character (0 Rebecca, 1 Billy) with the debug action.</summary>
    Task SwitchCharacterAsync(int charIndex, CancellationToken cancellationToken = default);
}

public static class BotSnapshotExtensions
{
    public static BotPlayerUnit ControlledUnit(this in BotSnapshot snapshot) =>
        snapshot.ControlledChar == 1 ? snapshot.BillyUnit : snapshot.RebeccaUnit;

    public static Vector3 StagePosition(this in BotPlayerUnit unit) => new(unit.PosX, unit.PosY, unit.PosZ);

    public static bool IsPlayable(this in BotSnapshot snapshot) =>
        (snapshot.SnapshotFlags & BotSnapshotFlags.RoomPlayable) != 0 &&
        (snapshot.SnapshotFlags & BotSnapshotFlags.RoomLoading) == 0 &&
        snapshot.Ui.DoorActive == 0 &&
        snapshot.Ui.EventActive == 0 &&
        snapshot.Ui.MovieActive == 0 &&
        snapshot.Ui.DeadActive == 0;

    public static bool IsTransitioning(this in BotSnapshot snapshot) =>
        snapshot.Ui.DoorActive != 0 || (snapshot.SnapshotFlags & BotSnapshotFlags.RoomLoading) != 0;

    public static bool IsCinematic(this in BotSnapshot snapshot) =>
        snapshot.Ui.MovieActive != 0 || snapshot.Ui.EventActive != 0;

    public static bool IsSkippableCinematic(this in BotSnapshot snapshot) =>
        snapshot.Ui.MovieActive != 0 || snapshot.Ui.EventActive != 0 && snapshot.Ui.EventSkippable != 0;

    // An unskippable event can stop on a message page until a press. Jan 28 2025, ch04/2:
    // MessagePhase is 0 while the text types, 2 or 4 while the page waits, and 7 when no page waits (fades and normal play).
    // A waiting yes/no prompt reads RequestChoice 0 with ChoiceCount 2. ChoiceCount keeps 2 after the prompt closes,
    // and a later plain page waits with RequestChoice 1, so a page is a choice only with RequestChoice 0.
    public static bool IsMessageWaitingForPress(this in BotSnapshot snapshot) =>
        snapshot.Ui.MessagePhase is 2 or 4 && (snapshot.Ui.RequestChoice != 0 || snapshot.Ui.ChoiceCount == 0);

    // A paused message outside events (live trace of "It is locked" at sh04/2, #141): MessagePhase 0 while the
    // page types, 4 while it waits, 7 while it closes. Unlike IsMessageWaitingForPress, a choice is not held back:
    // F answers a paused yes/no prompt with its default, Yes, which a key door's use-item prompt needs.
    public static bool IsPausedPageWaiting(this in BotSnapshot snapshot) =>
        snapshot.Ui.MessagePhase is 2 or 4;

    public static bool IsMenuOpen(this in BotSnapshot snapshot) =>
        snapshot.Ui.PauseOpen != 0 || snapshot.Ui.InventoryOpen != 0 || snapshot.Ui.MapOpen != 0 || snapshot.Ui.FileOpen != 0;

    public static bool IsUiPaused(this in BotSnapshot snapshot) =>
        snapshot.GameArea == BotGameArea.Game &&
        (snapshot.SnapshotFlags & BotSnapshotFlags.InGameArea) != 0 &&
        (snapshot.SnapshotFlags & (BotSnapshotFlags.FromRoomHook | BotSnapshotFlags.RoomPlayable | BotSnapshotFlags.RoomLoading)) == 0 &&
        snapshot.Ui.DoorActive == 0 &&
        !snapshot.IsCinematic() &&
        snapshot.Ui.DeadActive == 0;
}

public static class BotKeyMap
{
    public static readonly IReadOnlyList<(BotKeys Key, byte Dik)> Keys =
    [
        (BotKeys.Forward, BotDikKeys.W),
        (BotKeys.Back, BotDikKeys.S),
        (BotKeys.TurnLeft, BotDikKeys.A),
        (BotKeys.TurnRight, BotDikKeys.D),
        (BotKeys.Interact, BotDikKeys.F),
        (BotKeys.Cancel, BotDikKeys.Escape),
        (BotKeys.Run, BotDikKeys.Space),
    ];

    public static BotInputCommand ToCommand(BotKeys keys, int frames)
    {
        var command = new BotInputCommand
        {
            Flags = BotInputFlags.Keyboard,
            TtlFrames = (uint)Math.Clamp(frames, 1, (int)BotProtocolConstants.MaxInputTtlFrames),
        };
        foreach (var (key, dik) in Keys)
        {
            if ((keys & key) != 0)
                command.SetKey(dik);
        }
        return command;
    }
}

public sealed class ChannelBotGame : IBotGame, IAsyncDisposable
{
    private readonly Stream? _ownedStream;
    private readonly BotGameplayClient _gameplay;
    private readonly BotDebugSetupClient _setup;

    public ChannelBotGame(Stream readStream, Stream writeStream, Stream? ownedStream = null)
    {
        _ownedStream = ownedStream;
        _gameplay = new BotGameplayClient(readStream, writeStream, ownsStream: false);
        _setup = new BotDebugSetupClient(readStream, writeStream, ownsStream: false);
    }

    public static async Task<ChannelBotGame> ConnectAsync(
        string pipeName = BotProtocolConstants.PipeName,
        int connectTimeoutMs = 5000,
        CancellationToken cancellationToken = default)
    {
        var pipe = new NamedPipeClientStream(".", pipeName, PipeDirection.InOut, PipeOptions.Asynchronous);
        try
        {
            await pipe.ConnectAsync(connectTimeoutMs, cancellationToken).ConfigureAwait(false);
        }
        catch
        {
            await pipe.DisposeAsync().ConfigureAwait(false);
            throw;
        }
        return new ChannelBotGame(pipe, pipe, pipe);
    }

    public Task<BotSnapshot> GetSnapshotAsync(CancellationToken cancellationToken = default) =>
        _gameplay.GetSnapshotAsync(cancellationToken);

    public Task<BotSnapshot?> WaitFrameAsync(uint afterFrame, uint timeoutMs, CancellationToken cancellationToken = default) =>
        _gameplay.WaitNextFrameAsync(afterFrame, Math.Min(timeoutMs, BotProtocolConstants.MaxWaitTimeoutMs), cancellationToken);

    public async Task PressAsync(BotKeys keys, int frames, CancellationToken cancellationToken = default)
    {
        if (keys == BotKeys.None)
        {
            await ReleaseAsync(cancellationToken).ConfigureAwait(false);
            return;
        }
        await _gameplay.SendInputAsync(BotKeyMap.ToCommand(keys, frames), cancellationToken).ConfigureAwait(false);
    }

    public async Task ReleaseAsync(CancellationToken cancellationToken = default) =>
        await _gameplay.ClearInputAsync(cancellationToken).ConfigureAwait(false);

    public async Task WarpAsync(int roomId, int entry, CancellationToken cancellationToken = default) =>
        await _setup.WarpRoomAsync(roomId, entry, cancellationToken).ConfigureAwait(false);

    public async Task TeleportAsync(Vector3 stagePosition, float yawRad, CancellationToken cancellationToken = default) =>
        await _setup.TeleportAsync(stagePosition.X, stagePosition.Y, stagePosition.Z, yawRad, cancellationToken: cancellationToken)
            .ConfigureAwait(false);

    public async Task SetInvincibleAsync(bool enabled, CancellationToken cancellationToken = default) =>
        await _setup.SetInvincibleAsync(enabled, cancellationToken).ConfigureAwait(false);

    public async Task ClearBagAsync(CancellationToken cancellationToken = default) =>
        await _setup.ClearBagAsync(cancellationToken: cancellationToken).ConfigureAwait(false);

    public async Task GiveItemAsync(int itemId, int count, CancellationToken cancellationToken = default) =>
        await _setup.GiveItemAsync(itemId, count, cancellationToken: cancellationToken).ConfigureAwait(false);

    public async Task SwitchCharacterAsync(int charIndex, CancellationToken cancellationToken = default) =>
        await _setup.SwitchCharacterAsync(charIndex, cancellationToken).ConfigureAwait(false);

    public async ValueTask DisposeAsync()
    {
        try
        {
            if (_ownedStream is { CanWrite: true })
                await ReleaseAsync().ConfigureAwait(false);
        }
        catch (IOException)
        {
        }
        catch (ObjectDisposedException)
        {
        }
        catch (BotChannelException)
        {
        }
        await _gameplay.DisposeAsync().ConfigureAwait(false);
        await _setup.DisposeAsync().ConfigureAwait(false);
        if (_ownedStream is not null)
            await _ownedStream.DisposeAsync().ConfigureAwait(false);
    }
}
