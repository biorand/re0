using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;

namespace IntelOrca.Biohazard.BioRand.RE0.BotChannel;

public static class BotProtocolConstants
{
    public const string PipeName = "re0-enhanced-bot";
    public const string FullPipePath = @"\\.\pipe\re0-enhanced-bot";
    public const uint Magic = 0x544F4252u; // "RBOT"
    // The snapshot only grows at its end; the version stays 1 (the Bot Channel wiki page).
    public const ushort ProtocolVersion = 1;

    public const int FlagWordCount = 71;
    public const int MaxFlagCount = FlagWordCount * 32; // 2,272
    public const int BagSlotCount = 6;
    public const int BagExtraSlotCount = 2;
    public const int BagExtraSlotIndex = 8;
    public const int MaxCharaUnits = 48;
    public const int MaxPickups = 32;

    public const uint DefaultInputTtlFrames = 4;
    public const uint MaxInputTtlFrames = 300;
    public const uint DefaultWaitTimeoutMs = 1000;
    public const uint MaxWaitTimeoutMs = 30000;
    public const int MinRoomId = 0;
    public const int MaxRoomId = 0xAE;
    public const int MaxSaveSlot = 19;
    public const float MinSpeedMultiplier = 0.25f;
    public const float MaxSpeedMultiplier = 8.0f;
}

public enum BotMessageType : ushort
{
    Ping = 1,
    GetSnapshot = 2,
    WaitNextFrame = 3,
    SetInput = 4,
    ClearInput = 5,
    DebugAction = 6,

    AckReply = 0x8001,
    SnapshotReply = 0x8002,
    ErrorReply = 0x80FF,
}

public enum BotStatus : int
{
    Ok = 0,
    Timeout = 1,
    InvalidRequest = -1,
    QueueFull = -2,
    NotReady = -3,
    Rejected = -4,
    InternalError = -5,
}

[Flags]
public enum BotSnapshotFlags : uint
{
    None = 0,
    Valid = 1u << 0,
    FromRoomHook = 1u << 1,
    FromLateHook = 1u << 2,
    InGameArea = 1u << 3,
    RoomPlayable = 1u << 4,
    RoomLoading = 1u << 5,
    Paused = 1u << 6,
    InputActive = 1u << 7,
    Invincible = 1u << 8,
    SpeedEnabled = 1u << 9,
}

public enum BotGameArea : int
{
    Unknown = 0,
    Startup = 1,
    Logo = 2,
    Title = 3,
    InGameStart = 4,
    Game = 5,
    Result = 6,
    Credit = 7,
    StaffRoll = 8,
    LeechHunterStartup = 9,
    LeechHunterTitle = 10,
}

[Flags]
public enum BotInputFlags : uint
{
    None = 0,
    Keyboard = 1u << 0,
    Pad = 1u << 1,
    SuppressHuman = 1u << 2,
    Clear = 1u << 3,
}

[Flags]
public enum BotUnitStatusMask : uint
{
    None = 0,
    Invincible = 1u << 0,
}

[Flags]
public enum BotDebugActionFlags : uint
{
    None = 0,
    TeleportSetYaw = 1u << 0,
}

public enum BotDebugActionKind : uint
{
    WarpRoom = 1,
    Teleport = 2,
    GiveItem = 3,
    SetBagSlot = 4,
    EquipSlot = 5,
    ClearBag = 6,
    SetFlag = 7,
    SaveSlot = 8,
    LoadSlot = 9,
    SwitchCharacter = 10,
    SetHp = 11,
    SetInvincible = 12,
    SetTeamMode = 13,
    SetSpeedMultiplier = 14,
    // 15 is CoopTest on the co-op branches.
    OpenItemBox = 16,
    AudioTest = 19,
    SaveGame = 20,
    LoaderTest = 21, // the pause menu and the reload after a death: i0 = 0 report, 1 game over, 2 load slot i1 from the title, 3 forget the slot
    DisplayTest = 22, // full screen and Alt: i0 = 0 report the window, 1 post Alt+Enter, 2 post Alt, 3 post SC_KEYMENU i1, 4 Fullscreen setting i1 (1 exclusive), 5 report monitor/picture/menu mode, 6 map screen point i1 = x | y << 16 as the mouse
}

[Flags]
public enum BotXInputButtons : ushort
{
    None = 0,
    DPadUp = 0x0001,
    DPadDown = 0x0002,
    DPadLeft = 0x0004,
    DPadRight = 0x0008,
    Start = 0x0010,
    Back = 0x0020,
    LeftThumb = 0x0040,
    RightThumb = 0x0080,
    LeftShoulder = 0x0100,
    RightShoulder = 0x0200,
    A = 0x1000,
    B = 0x2000,
    X = 0x4000,
    Y = 0x8000,
}

/// <summary>
/// DirectInput keyboard scan codes (PC/AT Set 1 with 0x80 | scancode for extended keys).
/// </summary>
public static class BotDikKeys
{
    public const byte Escape = 0x01;
    public const byte One = 0x02;
    public const byte Two = 0x03;
    public const byte Tab = 0x0F;
    public const byte Q = 0x10;
    public const byte W = 0x11;
    public const byte E = 0x12;
    public const byte R = 0x13;
    public const byte I = 0x17;
    public const byte Return = 0x1C;
    public const byte LControl = 0x1D;
    public const byte A = 0x1E;
    public const byte S = 0x1F;
    public const byte D = 0x20;
    public const byte F = 0x21;
    public const byte LShift = 0x2A;
    public const byte Z = 0x2C;
    public const byte X = 0x2D;
    public const byte C = 0x2E;
    public const byte V = 0x2F;
    public const byte M = 0x32;
    public const byte RShift = 0x36;
    public const byte Space = 0x39;
    public const byte Up = 0xC8;
    public const byte Left = 0xCB;
    public const byte Right = 0xCD;
    public const byte Down = 0xD0;
}

[StructLayout(LayoutKind.Sequential, Pack = 1)]
public struct BotMessageHeader
{
    public uint Magic;
    public ushort Version;
    public BotMessageType Type;
    public uint Seq;
    public uint PayloadSize;
}

[StructLayout(LayoutKind.Sequential, Pack = 1)]
public struct BotSnapshotRequest
{
    public uint AfterFrame;
    public uint TimeoutMs;
}

[StructLayout(LayoutKind.Sequential, Pack = 1)]
public unsafe struct BotAck
{
    public BotStatus Status;
    public uint FrameNumber;
    public uint ActionId;
    public uint Reserved;
    public fixed byte MessageBytes[64];

    public readonly string GetMessage()
    {
        fixed (byte* p = MessageBytes)
        {
            return BotMarshal.ReadAsciiZ(p, 64);
        }
    }

    public void SetMessage(string text)
    {
        fixed (byte* p = MessageBytes)
        {
            BotMarshal.WriteAsciiZ(p, 64, text);
        }
    }
}

[StructLayout(LayoutKind.Sequential, Pack = 1)]
public unsafe struct BotInputCommand
{
    public BotInputFlags Flags;
    public uint TtlFrames;
    public fixed byte Keys[256];
    public BotXInputButtons PadButtons;
    public byte LeftTrigger;
    public byte RightTrigger;
    public short ThumbLX;
    public short ThumbLY;
    public short ThumbRX;
    public short ThumbRY;
    public uint Reserved;

    public void SetKey(byte dikCode, bool pressed = true)
    {
        Keys[dikCode] = pressed ? (byte)0x80 : (byte)0;
    }
}

[StructLayout(LayoutKind.Sequential, Pack = 1)]
public struct BotDebugAction
{
    public BotDebugActionKind Kind;
    public BotDebugActionFlags Flags;
    public int I0;
    public int I1;
    public int I2;
    public int I3;
    public float F0;
    public float F1;
    public float F2;
    public float F3;
    public uint Reserved0;
    public uint Reserved1;
}

[StructLayout(LayoutKind.Sequential, Pack = 1)]
public struct BotItemSlot
{
    public int ItemId;
    public int Count;
}

[StructLayout(LayoutKind.Sequential, Pack = 1)]
public unsafe struct BotBagState
{
    public int OwnerCharId;
    public fixed byte SlotsRaw[BotProtocolConstants.BagSlotCount * 8];
    public int PersonalId;
    public int PersonalCount;
    public int EquippedSlot;
    public uint Valid;

    public readonly BotItemSlot GetSlot(int index)
    {
        if ((uint)index >= BotProtocolConstants.BagSlotCount)
            throw new ArgumentOutOfRangeException(nameof(index));
        fixed (byte* p = SlotsRaw)
        {
            return Unsafe.ReadUnaligned<BotItemSlot>(p + index * sizeof(BotItemSlot));
        }
    }
}

/// <summary>
/// A bag's slots past the six (appended at 3584): the game's bag size (6 or 8) and slot indices 8 and 9.
/// </summary>
[StructLayout(LayoutKind.Sequential, Pack = 1)]
public unsafe struct BotBagExtra
{
    public int SlotCount;
    public fixed byte SlotsRaw[BotProtocolConstants.BagExtraSlotCount * 8];

    /// <summary>Slot index 8 + <paramref name="index"/>.</summary>
    public readonly BotItemSlot GetSlot(int index)
    {
        if ((uint)index >= BotProtocolConstants.BagExtraSlotCount)
            throw new ArgumentOutOfRangeException(nameof(index));
        fixed (byte* p = SlotsRaw)
        {
            return Unsafe.ReadUnaligned<BotItemSlot>(p + index * sizeof(BotItemSlot));
        }
    }
}

[StructLayout(LayoutKind.Sequential, Pack = 1)]
public struct BotPlayerUnit
{
    public byte Present;
    public byte Controlled;
    public byte Poisoned;
    public byte Dying;
    public int CharId;
    public int Hp;
    public int MaxHp;
    public int ArrangeSlot;
    public uint UnitFlags;
    public float PosX;
    public float PosY;
    public float PosZ;
    public float Yaw;
    public int RoomId;
    public int CameraCut;
    public BotUnitStatusMask StatusMask;
    public uint Reserved;
}

[StructLayout(LayoutKind.Sequential, Pack = 1)]
public struct BotUiState
{
    public int SubMenuMode;
    public int MessagePhase;
    public int MessageGroup;
    public int MessageId;
    public int ChoiceType;
    public int ChoiceCount;
    public int ChoiceCursor;
    public int InventoryCursor;
    public int PartnerCursor;
    public int SaveOp;
    public int SaveSlot;
    public uint FadeColor;
    public byte MessageVisible;
    public byte RequestChoice;
    public byte OnPersonal;
    public byte PartnerOnPersonal;
    public byte InventoryOpen;
    public byte MapOpen;
    public byte FileOpen;
    public byte PauseOpen;
    public byte SaveBusy;
    public byte DoorActive;
    public byte MovieActive;
    public byte EventActive;
    public byte EventSkippable;
    public byte DeadActive;
    public byte FadeDone;
    public byte Reserved;
}

[StructLayout(LayoutKind.Sequential, Pack = 1)]
public struct BotCharaUnit
{
    public short SlotIndex;
    public byte Valid;
    public byte IsPlayer;
    public int CharId;
    public int State;
    public int Hp;
    public float PosX;
    public float PosY;
    public float PosZ;
    public float Yaw;
    public uint Flags;
}

[StructLayout(LayoutKind.Sequential, Pack = 1)]
public struct BotPickupItem
{
    public short SlotIndex;
    public byte Valid;
    public byte HasWorldPos;
    public int ItemId;
    public int Amount;
    public int RoomId;
    public int CameraCut;
    public uint PutFlags;
    public float PosX;
    public float PosY;
    public float PosZ;
}

[StructLayout(LayoutKind.Sequential, Pack = 1)]
public unsafe struct BotSnapshot
{
    public uint Version;
    public uint FrameNumber;
    public uint TickMs;
    public BotSnapshotFlags SnapshotFlags;
    public BotGameArea GameArea;
    public int GamePhase;
    public int RoomPhaseState;
    public int PendingPhase;
    public int StageIndex;
    public int RoomId;
    public int LoadedRoomId;
    public int EntryIndex;
    public int CameraCut;
    public int ControlledChar;
    public int TeamMode;
    public float SpeedMultiplier;
    public uint CharaCount;
    public uint PickupCount;
    public uint InputTtlRemaining;
    public int BaseRoomId;
    public fixed byte SceneCode[8];
    public BotPlayerUnit RebeccaUnit;
    public BotPlayerUnit BillyUnit;
    public BotBagState RebeccaBag;
    public BotBagState BillyBag;
    public BotUiState Ui;
    public fixed uint FlagWords[BotProtocolConstants.FlagWordCount];
    public fixed byte CharasRaw[BotProtocolConstants.MaxCharaUnits * 36];
    public fixed byte PickupsRaw[BotProtocolConstants.MaxPickups * 36];
    /// <summary>+3564: the title screen's state (TitleInfo, #171) where a loader has it; zero here.</summary>
    public fixed byte TitleReserved[20];
    public BotBagExtra RebeccaBagExtra;
    public BotBagExtra BillyBagExtra;

    public readonly string GetSceneCode()
    {
        fixed (byte* p = SceneCode)
        {
            return BotMarshal.ReadAsciiZ(p, 8);
        }
    }

    public void SetSceneCode(string code)
    {
        fixed (byte* p = SceneCode)
        {
            BotMarshal.WriteAsciiZ(p, 8, code);
        }
    }

    public readonly bool GetFlag(int flagId)
    {
        if ((uint)flagId >= BotProtocolConstants.MaxFlagCount)
            return false;
        int word = flagId >> 5;
        uint bit = 1u << (flagId & 31);
        return (FlagWords[word] & bit) != 0;
    }

    public void SetFlag(int flagId, bool value)
    {
        if ((uint)flagId >= BotProtocolConstants.MaxFlagCount)
            return;
        int word = flagId >> 5;
        uint bit = 1u << (flagId & 31);
        if (value)
            FlagWords[word] |= bit;
        else
            FlagWords[word] &= ~bit;
    }

    public readonly BotPlayerUnit GetUnit(int charIndex) => charIndex switch
    {
        0 => RebeccaUnit,
        1 => BillyUnit,
        _ => throw new ArgumentOutOfRangeException(nameof(charIndex))
    };

    public readonly BotBagState GetBag(int charIndex) => charIndex switch
    {
        0 => RebeccaBag,
        1 => BillyBag,
        _ => throw new ArgumentOutOfRangeException(nameof(charIndex))
    };

    public readonly BotBagExtra GetBagExtra(int charIndex) => charIndex switch
    {
        0 => RebeccaBagExtra,
        1 => BillyBagExtra,
        _ => throw new ArgumentOutOfRangeException(nameof(charIndex))
    };

    public readonly BotCharaUnit GetChara(int index)
    {
        if ((uint)index >= BotProtocolConstants.MaxCharaUnits)
            throw new ArgumentOutOfRangeException(nameof(index));
        fixed (byte* p = CharasRaw)
        {
            return Unsafe.ReadUnaligned<BotCharaUnit>(p + index * sizeof(BotCharaUnit));
        }
    }

    public void SetChara(int index, in BotCharaUnit value)
    {
        if ((uint)index >= BotProtocolConstants.MaxCharaUnits)
            throw new ArgumentOutOfRangeException(nameof(index));
        fixed (byte* p = CharasRaw)
        {
            Unsafe.WriteUnaligned(p + index * sizeof(BotCharaUnit), value);
        }
    }

    public readonly BotPickupItem GetPickup(int index)
    {
        if ((uint)index >= BotProtocolConstants.MaxPickups)
            throw new ArgumentOutOfRangeException(nameof(index));
        fixed (byte* p = PickupsRaw)
        {
            return Unsafe.ReadUnaligned<BotPickupItem>(p + index * sizeof(BotPickupItem));
        }
    }

    public void SetPickup(int index, in BotPickupItem value)
    {
        if ((uint)index >= BotProtocolConstants.MaxPickups)
            throw new ArgumentOutOfRangeException(nameof(index));
        fixed (byte* p = PickupsRaw)
        {
            Unsafe.WriteUnaligned(p + index * sizeof(BotPickupItem), value);
        }
    }
}

public static unsafe class BotMarshal
{
    public static byte[] ToBytes<T>(in T value) where T : unmanaged
    {
        var bytes = new byte[sizeof(T)];
        fixed (byte* dst = bytes)
        {
            Unsafe.WriteUnaligned(dst, value);
        }
        return bytes;
    }

    public static T FromBytes<T>(ReadOnlySpan<byte> source) where T : unmanaged
    {
        if (source.Length < sizeof(T))
            throw new ArgumentException($"Expected at least {sizeof(T)} bytes for {typeof(T).Name}, got {source.Length}.", nameof(source));
        return Unsafe.ReadUnaligned<T>(ref MemoryMarshal.GetReference(source));
    }

    internal static string ReadAsciiZ(byte* ptr, int capacity)
    {
        int len = 0;
        while (len < capacity && ptr[len] != 0)
            len++;
        return Encoding.UTF8.GetString(ptr, len);
    }

    internal static void WriteAsciiZ(byte* ptr, int capacity, string text)
    {
        new Span<byte>(ptr, capacity).Clear();
        if (string.IsNullOrEmpty(text))
            return;
        var bytes = Encoding.UTF8.GetBytes(text);
        bytes.AsSpan(0, Math.Min(bytes.Length, capacity - 1)).CopyTo(new Span<byte>(ptr, capacity));
    }
}
