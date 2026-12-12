using System.IO.Pipes;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using IntelOrca.Biohazard.BioRand.RE0.BotChannel;
using IntelOrca.Biohazard.BioRand.RE0.Mod;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

public class BotChannelTests
{
    [Fact]
    public void StructSizesAndOffsets_MatchNativeWireFormat()
    {
        Assert.Equal(16, Marshal.SizeOf<BotMessageHeader>());
        Assert.Equal(8, Marshal.SizeOf<BotSnapshotRequest>());
        Assert.Equal(80, Marshal.SizeOf<BotAck>());
        Assert.Equal(280, Marshal.SizeOf<BotInputCommand>());
        Assert.Equal(48, Marshal.SizeOf<BotDebugAction>());
        Assert.Equal(8, Marshal.SizeOf<BotItemSlot>());
        Assert.Equal(68, Marshal.SizeOf<BotBagState>());
        Assert.Equal(56, Marshal.SizeOf<BotPlayerUnit>());
        Assert.Equal(64, Marshal.SizeOf<BotUiState>());
        Assert.Equal(36, Marshal.SizeOf<BotCharaUnit>());
        Assert.Equal(36, Marshal.SizeOf<BotPickupItem>());
        Assert.Equal(20, Marshal.SizeOf<BotTitleInfo>());
        Assert.Equal(3584, Marshal.SizeOf<BotSnapshot>());

        Assert.Equal(Unsafe.SizeOf<BotSnapshot>(), Marshal.SizeOf<BotSnapshot>());

        Assert.Equal(0, (int)Marshal.OffsetOf<BotMessageHeader>(nameof(BotMessageHeader.Magic)));
        Assert.Equal(4, (int)Marshal.OffsetOf<BotMessageHeader>(nameof(BotMessageHeader.Version)));
        Assert.Equal(6, (int)Marshal.OffsetOf<BotMessageHeader>(nameof(BotMessageHeader.Type)));
        Assert.Equal(8, (int)Marshal.OffsetOf<BotMessageHeader>(nameof(BotMessageHeader.Seq)));
        Assert.Equal(12, (int)Marshal.OffsetOf<BotMessageHeader>(nameof(BotMessageHeader.PayloadSize)));

        Assert.Equal(8, (int)Marshal.OffsetOf<BotInputCommand>(nameof(BotInputCommand.Keys)));
        Assert.Equal(264, (int)Marshal.OffsetOf<BotInputCommand>(nameof(BotInputCommand.PadButtons)));
        Assert.Equal(268, (int)Marshal.OffsetOf<BotInputCommand>(nameof(BotInputCommand.ThumbLX)));
        Assert.Equal(276, (int)Marshal.OffsetOf<BotInputCommand>(nameof(BotInputCommand.Reserved)));

        Assert.Equal(24, (int)Marshal.OffsetOf<BotDebugAction>(nameof(BotDebugAction.F0)));
        Assert.Equal(40, (int)Marshal.OffsetOf<BotDebugAction>(nameof(BotDebugAction.Reserved0)));

        Assert.Equal(0, (int)Marshal.OffsetOf<BotSnapshot>(nameof(BotSnapshot.Version)));
        Assert.Equal(4, (int)Marshal.OffsetOf<BotSnapshot>(nameof(BotSnapshot.FrameNumber)));
        Assert.Equal(8, (int)Marshal.OffsetOf<BotSnapshot>(nameof(BotSnapshot.TickMs)));
        Assert.Equal(32, (int)Marshal.OffsetOf<BotSnapshot>(nameof(BotSnapshot.StageIndex)));
        Assert.Equal(76, (int)Marshal.OffsetOf<BotSnapshot>(nameof(BotSnapshot.BaseRoomId)));
        Assert.Equal(80, (int)Marshal.OffsetOf<BotSnapshot>(nameof(BotSnapshot.SceneCode)));
        Assert.Equal(88, (int)Marshal.OffsetOf<BotSnapshot>(nameof(BotSnapshot.RebeccaUnit)));
        Assert.Equal(144, (int)Marshal.OffsetOf<BotSnapshot>(nameof(BotSnapshot.BillyUnit)));
        Assert.Equal(200, (int)Marshal.OffsetOf<BotSnapshot>(nameof(BotSnapshot.RebeccaBag)));
        Assert.Equal(268, (int)Marshal.OffsetOf<BotSnapshot>(nameof(BotSnapshot.BillyBag)));
        Assert.Equal(336, (int)Marshal.OffsetOf<BotSnapshot>(nameof(BotSnapshot.Ui)));
        Assert.Equal(400, (int)Marshal.OffsetOf<BotSnapshot>(nameof(BotSnapshot.FlagWords)));
        Assert.Equal(684, (int)Marshal.OffsetOf<BotSnapshot>(nameof(BotSnapshot.CharasRaw)));
        Assert.Equal(2412, (int)Marshal.OffsetOf<BotSnapshot>(nameof(BotSnapshot.PickupsRaw)));
        Assert.Equal(BotProtocolConstants.LegacySnapshotSize, (int)Marshal.OffsetOf<BotSnapshot>(nameof(BotSnapshot.Title)));

        Assert.Equal(0, (int)Marshal.OffsetOf<BotTitleInfo>(nameof(BotTitleInfo.Screen)));
        Assert.Equal(4, (int)Marshal.OffsetOf<BotTitleInfo>(nameof(BotTitleInfo.State)));
        Assert.Equal(8, (int)Marshal.OffsetOf<BotTitleInfo>(nameof(BotTitleInfo.Cursor)));
        Assert.Equal(12, (int)Marshal.OffsetOf<BotTitleInfo>(nameof(BotTitleInfo.Difficulty)));
        Assert.Equal(16, (int)Marshal.OffsetOf<BotTitleInfo>(nameof(BotTitleInfo.NewGameResult)));
    }

    [Fact]
    public void TitleActionWireValues_MatchLoader()
    {
        Assert.Equal(17u, (uint)BotDebugActionKind.NewGame);
        Assert.Equal(18u, (uint)BotDebugActionKind.SkipMovie);
        Assert.Equal(1, (int)BotNewGameFlags.DryRun);
        Assert.Equal(1, (int)BotDifficulty.Normal);
        Assert.Equal(6, (int)BotTitleScreen.MainMenu);
        Assert.Equal(7, (int)BotTitleScreen.Difficulty);
        Assert.Equal(13, (int)BotTitleScreen.Starting);
        Assert.Equal((byte)2, (byte)BotNewGameResult.Started);
        Assert.Equal((byte)4, (byte)BotNewGameResult.Failed);
    }

    [Theory]
    [InlineData(BotProtocolConstants.LegacySnapshotSize)]
    [InlineData(3584)]
    [InlineData(3600)] // a newer loader with more appended fields
    public async Task SnapshotReply_AcceptsLegacyCurrentAndLongerPayloads(int payloadSize)
    {
        var snap = new BotSnapshot { Version = 1, FrameNumber = 42, RoomId = 7 };
        snap.Title = new BotTitleInfo
        {
            Screen = BotTitleScreen.MainMenu,
            State = BotProtocolConstants.TitleStateMainMenuInput,
            Cursor = 0,
            Difficulty = 1,
            NewGameResult = BotNewGameResult.Queued,
        };
        var full = BotMarshal.ToBytes(in snap);
        var payload = new byte[payloadSize];
        Array.Copy(full, payload, Math.Min(full.Length, payloadSize));

        using var inPipe = new MemoryStream();
        using var outPipe = new MemoryStream();
        var hdr = new BotMessageHeader
        {
            Magic = BotProtocolConstants.Magic,
            Version = BotProtocolConstants.ProtocolVersion,
            Type = BotMessageType.SnapshotReply,
            Seq = 1,
            PayloadSize = (uint)payload.Length,
        };
        await inPipe.WriteAsync(BotMarshal.ToBytes(in hdr));
        await inPipe.WriteAsync(payload);
        inPipe.Position = 0;

        await using var client = new BotGameplayClient(inPipe, outPipe, ownsStream: false);
        var read = await client.GetSnapshotAsync();
        Assert.Equal(42u, read.FrameNumber);
        Assert.Equal(7, read.RoomId);
        if (payloadSize == BotProtocolConstants.LegacySnapshotSize)
        {
            Assert.Equal(BotTitleScreen.None, read.Title.Screen);
            Assert.Equal(BotNewGameResult.None, read.Title.NewGameResult);
            // A zero-filled TitleInfo would read as Intro / cursor 0 / Easy.
            Assert.Equal(-1, read.Title.State);
            Assert.Equal(-1, read.Title.Cursor);
            Assert.Equal(-1, read.Title.Difficulty);
        }
        else
        {
            Assert.Equal(BotTitleScreen.MainMenu, read.Title.Screen);
            Assert.Equal(0x20, read.Title.State);
            Assert.Equal(1, read.Title.Difficulty);
            Assert.Equal(BotNewGameResult.Queued, read.Title.NewGameResult);
        }
    }

    [Fact]
    public async Task SnapshotReply_RejectsPayloadShorterThanLegacy()
    {
        using var inPipe = new MemoryStream();
        using var outPipe = new MemoryStream();
        var hdr = new BotMessageHeader
        {
            Magic = BotProtocolConstants.Magic,
            Version = BotProtocolConstants.ProtocolVersion,
            Type = BotMessageType.SnapshotReply,
            Seq = 1,
            PayloadSize = 100,
        };
        await inPipe.WriteAsync(BotMarshal.ToBytes(in hdr));
        await inPipe.WriteAsync(new byte[100]);
        inPipe.Position = 0;

        await using var client = new BotGameplayClient(inPipe, outPipe, ownsStream: false);
        await Assert.ThrowsAsync<BotChannelException>(() => client.GetSnapshotAsync());
    }

    [Fact]
    public void DikArrowConstants_UseExtendedScanCodes()
    {
        Assert.Equal((byte)0xC8, BotDikKeys.Up);
        Assert.Equal((byte)0xCB, BotDikKeys.Left);
        Assert.Equal((byte)0xCD, BotDikKeys.Right);
        Assert.Equal((byte)0xD0, BotDikKeys.Down);
        Assert.Equal((byte)0x1C, BotDikKeys.Return);
    }

    [Fact]
    public void SnapshotHelpers_DecodeFlagsSceneCodeAndIndexedEntries()
    {
        var snap = new BotSnapshot
        {
            Version = BotProtocolConstants.ProtocolVersion,
            FrameNumber = 42,
            RoomId = 5,
            CharaCount = 1,
            PickupCount = 1,
        };
        snap.SetSceneCode("tr05");
        snap.SetFlag(35, true);

        var chara = new BotCharaUnit { SlotIndex = 2, Valid = 1, IsPlayer = 0, CharId = 0x10, Hp = 100 };
        snap.SetChara(0, in chara);

        var pickup = new BotPickupItem { SlotIndex = 1, Valid = 1, HasWorldPos = 1, ItemId = 43, Amount = 15, RoomId = 5 };
        snap.SetPickup(0, in pickup);

        Assert.Equal("tr05", snap.GetSceneCode());
        Assert.True(snap.GetFlag(35));
        Assert.False(snap.GetFlag(34));
        Assert.False(snap.GetFlag(BotProtocolConstants.MaxFlagCount));
        Assert.Equal(0x10, snap.GetChara(0).CharId);
        Assert.Equal(43, snap.GetPickup(0).ItemId);
    }

    [Fact]
    public void BotGameplayClient_HasNoStateChangingMethodExceptInput()
    {
        var forbiddenSubstrings = new[]
        {
            "Debug", "Warp", "Teleport", "Give", "Bag", "Equip", "Flag",
            "Save", "Load", "Switch", "Hp", "Health", "Invincible", "Team", "Speed"
        };

        var allowedMethodNames = new HashSet<string>(StringComparer.Ordinal)
        {
            "get_IsConnected",
            "PingAsync",
            "GetSnapshotAsync",
            "WaitNextFrameAsync",
            "SendInputAsync",
            "ClearInputAsync",
            "Dispose",
            "DisposeAsync",
            // Inherited System.Object methods
            "GetType",
            "ToString",
            "Equals",
            "GetHashCode",
        };

        foreach (var type in new[] { typeof(IBotGameplayContext), typeof(BotGameplayClient) })
        {
            var methods = type.GetMethods(BindingFlags.Instance | BindingFlags.Public);
            foreach (var method in methods)
            {
                Assert.Contains(method.Name, allowedMethodNames);
                foreach (var forbidden in forbiddenSubstrings)
                {
                    Assert.DoesNotContain(forbidden, method.Name, StringComparison.OrdinalIgnoreCase);
                }
                foreach (var param in method.GetParameters())
                {
                    Assert.NotEqual(typeof(BotDebugAction), param.ParameterType);
                    Assert.NotEqual(typeof(BotDebugActionKind), param.ParameterType);
                }
            }
        }
    }

    [Theory]
    [InlineData("biorand-debug.ini")]
    [InlineData("nativePC\\Biorand-Debug.ini")]
    public void ModBuilder_RejectsBotEnabledDebugIni(string path)
    {
        var iniBytes = Encoding.ASCII.GetBytes("bot=1\nbot_speed=2.0\n");
        Assert.Throws<ArgumentException>(() => new ModBuilder("unused").AddFile(path, iniBytes));
    }

    [Fact]
    public async Task GameplayAndDebugClients_RoundTripOverDuplexAnonymousPipes()
    {
        using var c2sRead = new AnonymousPipeServerStream(PipeDirection.In, HandleInheritability.None);
        using var c2sWrite = new AnonymousPipeClientStream(PipeDirection.Out, c2sRead.ClientSafePipeHandle);
        using var s2cWrite = new AnonymousPipeServerStream(PipeDirection.Out, HandleInheritability.None);
        using var s2cRead = new AnonymousPipeClientStream(PipeDirection.In, s2cWrite.ClientSafePipeHandle);

        var receivedActions = new List<BotDebugAction>();
        var receivedInputs = new List<BotInputCommand>();
        var serverTask = Task.Run(async () =>
        {
            uint frame = 10;
            for (int i = 0; i < 8; i++)
            {
                var hdrBuf = await ReadExactAsync(c2sRead, 16);
                var hdr = BotMarshal.FromBytes<BotMessageHeader>(hdrBuf);
                var payload = hdr.PayloadSize > 0 ? await ReadExactAsync(c2sRead, (int)hdr.PayloadSize) : [];
                frame++;

                switch (hdr.Type)
                {
                    case BotMessageType.Ping:
                        await WriteAckAsync(s2cWrite, hdr.Seq, BotStatus.Ok, frame, 0, "pong");
                        break;
                    case BotMessageType.GetSnapshot:
                    {
                        var snap = new BotSnapshot { Version = 1, FrameNumber = frame, RoomId = 5 };
                        await WriteSnapshotAsync(s2cWrite, hdr.Seq, snap);
                        break;
                    }
                    case BotMessageType.WaitNextFrame:
                    {
                        var req = BotMarshal.FromBytes<BotSnapshotRequest>(payload);
                        if (req.AfterFrame >= 999)
                            await WriteAckAsync(s2cWrite, hdr.Seq, BotStatus.Timeout, frame, 0, "wait timed out");
                        else
                        {
                            var snap = new BotSnapshot { Version = 1, FrameNumber = req.AfterFrame + 1, RoomId = 6 };
                            await WriteSnapshotAsync(s2cWrite, hdr.Seq, snap);
                        }
                        break;
                    }
                    case BotMessageType.SetInput:
                        receivedInputs.Add(BotMarshal.FromBytes<BotInputCommand>(payload));
                        await WriteAckAsync(s2cWrite, hdr.Seq, BotStatus.Ok, frame, 0, "ok");
                        break;
                    case BotMessageType.DebugAction:
                        receivedActions.Add(BotMarshal.FromBytes<BotDebugAction>(payload));
                        await WriteAckAsync(s2cWrite, hdr.Seq, BotStatus.Ok, frame, 7, "queued");
                        break;
                    default:
                        await WriteAckAsync(s2cWrite, hdr.Seq, BotStatus.InvalidRequest, frame, 0, "bad");
                        break;
                }
            }
        });

        await using var gameplay = new BotGameplayClient(s2cRead, c2sWrite, ownsStream: false);
        var pong = await gameplay.PingAsync();
        Assert.Equal(BotStatus.Ok, pong.Status);
        Assert.Equal("pong", pong.GetMessage());

        var snap = await gameplay.GetSnapshotAsync();
        Assert.Equal(5, snap.RoomId);

        var next = await gameplay.WaitNextFrameAsync(snap.FrameNumber);
        Assert.NotNull(next);
        Assert.Equal(snap.FrameNumber + 1, next.Value.FrameNumber);
        Assert.Equal(6, next.Value.RoomId);

        var timedOut = await gameplay.WaitNextFrameAsync(999, timeoutMs: 50);
        Assert.Null(timedOut);

        var cmd = new BotInputCommand { Flags = BotInputFlags.Keyboard, TtlFrames = 8 };
        cmd.SetKey(BotDikKeys.Up);
        var inputAck = await gameplay.SendInputAsync(cmd);
        Assert.Equal(BotStatus.Ok, inputAck.Status);

        await using var setup = new BotDebugSetupClient(s2cRead, c2sWrite, ownsStream: false);
        var dbgAck = await setup.WarpRoomAsync(5, 1);
        Assert.Equal(7u, dbgAck.ActionId);
        Assert.Equal(BotStatus.Ok, (await setup.NewGameAsync(BotDifficulty.Hard, BotNewGameFlags.DryRun)).Status);
        Assert.Equal(BotStatus.Ok, (await setup.SkipMovieAsync()).Status);

        await serverTask;
        Assert.Single(receivedInputs);
        Assert.Equal(3, receivedActions.Count);
        Assert.Equal(BotDebugActionKind.WarpRoom, receivedActions[0].Kind);
        Assert.Equal(5, receivedActions[0].I0);
        Assert.Equal(1, receivedActions[0].I1);
        Assert.Equal(BotDebugActionKind.NewGame, receivedActions[1].Kind);
        Assert.Equal(2, receivedActions[1].I0);
        Assert.Equal(1, receivedActions[1].I1);
        Assert.Equal(BotDebugActionKind.SkipMovie, receivedActions[2].Kind);
        Assert.Equal(0, receivedActions[2].I0);
    }

    [Fact]
    public async Task Client_RejectsErrorAndCorruptReplies()
    {
        using var outPipe = new MemoryStream();
        using var inPipe = new MemoryStream();
        var errHeader = new BotMessageHeader
        {
            Magic = BotProtocolConstants.Magic,
            Version = BotProtocolConstants.ProtocolVersion,
            Type = BotMessageType.ErrorReply,
            Seq = 1,
            PayloadSize = 80,
        };
        var errAck = new BotAck { Status = BotStatus.Rejected, FrameNumber = 3 };
        await inPipe.WriteAsync(BotMarshal.ToBytes(in errHeader));
        await inPipe.WriteAsync(BotMarshal.ToBytes(in errAck));
        inPipe.Position = 0;

        await using var client = new BotGameplayClient(inPipe, outPipe, ownsStream: false);
        var ex = await Assert.ThrowsAsync<BotChannelException>(() => client.PingAsync());
        Assert.Equal(BotStatus.Rejected, ex.Status);
    }

    private static async Task<byte[]> ReadExactAsync(Stream s, int count)
    {
        var buf = new byte[count];
        int offset = 0;
        while (offset < count)
        {
            int n = await s.ReadAsync(buf.AsMemory(offset));
            if (n <= 0) throw new EndOfStreamException();
            offset += n;
        }
        return buf;
    }

    private static async Task WriteAckAsync(Stream s, uint seq, BotStatus status, uint frame, uint actionId, string msg)
    {
        var hdr = new BotMessageHeader
        {
            Magic = BotProtocolConstants.Magic,
            Version = BotProtocolConstants.ProtocolVersion,
            Type = status < BotStatus.Ok ? BotMessageType.ErrorReply : BotMessageType.AckReply,
            Seq = seq,
            PayloadSize = 80,
        };
        var ack = new BotAck { Status = status, FrameNumber = frame, ActionId = actionId };
        ack.SetMessage(msg);
        await s.WriteAsync(BotMarshal.ToBytes(in hdr));
        await s.WriteAsync(BotMarshal.ToBytes(in ack));
        await s.FlushAsync();
    }

    private static async Task WriteSnapshotAsync(Stream s, uint seq, BotSnapshot snap)
    {
        var hdr = new BotMessageHeader
        {
            Magic = BotProtocolConstants.Magic,
            Version = BotProtocolConstants.ProtocolVersion,
            Type = BotMessageType.SnapshotReply,
            Seq = seq,
            PayloadSize = (uint)Marshal.SizeOf<BotSnapshot>(),
        };
        await s.WriteAsync(BotMarshal.ToBytes(in hdr));
        await s.WriteAsync(BotMarshal.ToBytes(in snap));
        await s.FlushAsync();
    }
}
