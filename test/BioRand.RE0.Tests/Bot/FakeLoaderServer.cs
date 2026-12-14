using System.Numerics;
using IntelOrca.Biohazard.BioRand.RE0.Bot;
using IntelOrca.Biohazard.BioRand.RE0.BotChannel;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests.Bot;

internal sealed class FakeLoaderServer(Stream fromClient, Stream toClient, SimulatedGame game)
{
    private uint _nextActionId = 1;

    public List<BotMessageType> Requests { get; } = [];
    public List<BotInputCommand> Inputs { get; } = [];
    public List<BotDebugAction> Actions { get; } = [];

    public async Task RunAsync()
    {
        while (true)
        {
            byte[] headerBytes;
            try
            {
                headerBytes = await ReadExactAsync(fromClient, 16);
            }
            catch (EndOfStreamException)
            {
                return;
            }
            var header = BotMarshal.FromBytes<BotMessageHeader>(headerBytes);
            var payload = header.PayloadSize > 0 ? await ReadExactAsync(fromClient, (int)header.PayloadSize) : [];
            Requests.Add(header.Type);
            switch (header.Type)
            {
                case BotMessageType.Ping:
                    await AckAsync(header.Seq, BotStatus.Ok, 0, "pong");
                    break;
                case BotMessageType.GetSnapshot:
                    await SnapshotAsync(header.Seq, game.Snapshot());
                    break;
                case BotMessageType.WaitNextFrame:
                {
                    var request = BotMarshal.FromBytes<BotSnapshotRequest>(payload);
                    if (game.WaitFrame(request.AfterFrame) is { } snapshot)
                        await SnapshotAsync(header.Seq, snapshot);
                    else
                        await AckAsync(header.Seq, BotStatus.Timeout, 0, "timeout");
                    break;
                }
                case BotMessageType.SetInput:
                {
                    var command = BotMarshal.FromBytes<BotInputCommand>(payload);
                    Inputs.Add(command);
                    game.Press(ToKeys(command), (int)command.TtlFrames);
                    await AckAsync(header.Seq, BotStatus.Ok, 0, "ok");
                    break;
                }
                case BotMessageType.ClearInput:
                    game.Release();
                    await AckAsync(header.Seq, BotStatus.Ok, 0, "cleared");
                    break;
                case BotMessageType.DebugAction:
                {
                    var action = BotMarshal.FromBytes<BotDebugAction>(payload);
                    Actions.Add(action);
                    bool ok = action.Kind switch
                    {
                        BotDebugActionKind.WarpRoom => game.QueueWarp(action.I0, action.I1),
                        BotDebugActionKind.Teleport => Teleport(action),
                        BotDebugActionKind.SetInvincible => SetInvincible(action),
                        BotDebugActionKind.ClearBag => Run(() => game.Bag.Clear()),
                        BotDebugActionKind.GiveItem => Run(() => game.Bag.Add(action.I0)),
                        _ => false,
                    };
                    await AckAsync(header.Seq, ok ? BotStatus.Ok : BotStatus.Rejected, ok ? _nextActionId++ : 0, ok ? "queued" : "rejected");
                    break;
                }
                default:
                    await AckAsync(header.Seq, BotStatus.InvalidRequest, 0, "bad request");
                    break;
            }
        }
    }

    private bool Teleport(BotDebugAction action)
    {
        game.Teleport(new Vector3(action.F0, action.F1, action.F2), action.F3);
        return true;
    }

    private static bool Run(Action action)
    {
        action();
        return true;
    }

    private bool SetInvincible(BotDebugAction action)
    {
        game.SetInvincible(action.I0 != 0);
        return true;
    }

    public static BotKeys ToKeys(BotInputCommand command)
    {
        const int keysOffset = 8;
        var bytes = BotMarshal.ToBytes(in command);
        var keys = BotKeys.None;
        foreach (var (key, dik) in BotKeyMap.Keys)
        {
            if ((bytes[keysOffset + dik] & 0x80) != 0)
                keys |= key;
        }
        return keys;
    }

    private async Task AckAsync(uint seq, BotStatus status, uint actionId, string message)
    {
        var ack = new BotAck { Status = status, FrameNumber = game.Snapshot().FrameNumber, ActionId = actionId };
        ack.SetMessage(message);
        var type = status < BotStatus.Ok ? BotMessageType.ErrorReply : BotMessageType.AckReply;
        await WriteAsync(type, seq, BotMarshal.ToBytes(in ack));
    }

    private Task SnapshotAsync(uint seq, BotSnapshot snapshot) =>
        WriteAsync(BotMessageType.SnapshotReply, seq, BotMarshal.ToBytes(in snapshot));

    private async Task WriteAsync(BotMessageType type, uint seq, byte[] payload)
    {
        var header = new BotMessageHeader
        {
            Magic = BotProtocolConstants.Magic,
            Version = BotProtocolConstants.ProtocolVersion,
            Type = type,
            Seq = seq,
            PayloadSize = (uint)payload.Length,
        };
        await toClient.WriteAsync(BotMarshal.ToBytes(in header));
        await toClient.WriteAsync(payload);
        await toClient.FlushAsync();
    }

    private static async Task<byte[]> ReadExactAsync(Stream stream, int count)
    {
        var buffer = new byte[count];
        int offset = 0;
        while (offset < count)
        {
            int n = await stream.ReadAsync(buffer.AsMemory(offset));
            if (n <= 0)
                throw new EndOfStreamException();
            offset += n;
        }
        return buffer;
    }
}
