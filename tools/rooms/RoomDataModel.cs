namespace IntelOrca.Biohazard.BioRand.RE0.Rooms;

public sealed class RoomDataIndex
{
    public int Format { get; set; } = 1;
    public int RoomCount { get; set; }
    public int CanonicalCount { get; set; }
    public int VariantCount { get; set; }
    public float CellSize { get; set; }
    public float PlayerRadius { get; set; }
    public List<RoomIndexEntry> Rooms { get; set; } = [];
}

public sealed class RoomIndexEntry
{
    public string Id { get; set; } = "";
    public int RoomId { get; set; }
    public string File { get; set; } = "";
    public string Name { get; set; } = "";
    public bool IsVariant { get; set; }
    public string? Base { get; set; }
    public int? VariantFlag { get; set; }
    public int FloorLevels { get; set; }
    public int WalkableCells { get; set; }
    public int Entries { get; set; }
    public int UsableEntries { get; set; }
    public int Cameras { get; set; }
    public int Zones { get; set; }
    public int Doors { get; set; }
    public int Pickups { get; set; }
    public int Enemies { get; set; }
    public bool HasSave { get; set; }
    public bool HasItemBox { get; set; }
    public int NotesCount { get; set; }
}

public sealed class RoomDataDocument
{
    public int Format { get; set; } = 1;
    public string Id { get; set; } = "";
    public int RoomId { get; set; }
    public string? Base { get; set; }
    public int? VariantFlag { get; set; }
    public List<RoomVariantRef> Variants { get; set; } = [];
    public string Name { get; set; } = "";
    public List<string> Tags { get; set; } = [];
    public float[] Translation { get; set; } = [0f, 0f, 0f];
    public RoomBoundsDto Bounds { get; set; } = new();
    public RoomFloorData Floor { get; set; } = new();
    public List<RoomWallGroup> Walls { get; set; } = [];
    public List<RoomEntryData> Entries { get; set; } = [];
    public List<RoomCameraData> Cameras { get; set; } = [];
    public List<RoomZoneData> Zones { get; set; } = [];
    public List<RoomZoneData> CameraZones { get; set; } = [];
    public List<RoomSimpleZoneData> FootstepZones { get; set; } = [];
    public List<RoomSimpleZoneData> NoDropZones { get; set; } = [];
    public List<RoomTriggerData> UnboundTriggers { get; set; } = [];
    public List<RoomDoorData> Doors { get; set; } = [];
    public List<RoomPickupData> Pickups { get; set; } = [];
    public List<RoomScriptPickupData> ScriptPickups { get; set; } = [];
    public List<RoomEnemyData> Enemies { get; set; } = [];
    public RoomSaveData? Save { get; set; }
    public RoomItemBoxData? ItemBox { get; set; }
    public List<string> Notes { get; set; } = [];
}

public sealed class RoomVariantRef
{
    public string Scene { get; set; } = "";
    public int Flag { get; set; }
    public bool HasSceneArc { get; set; }
    public bool Self { get; set; }
}

public sealed class RoomBoundsDto
{
    public float[] Min { get; set; } = [0f, 0f, 0f];
    public float[] Max { get; set; } = [0f, 0f, 0f];
}

public sealed class RoomFloorData
{
    public float CellSize { get; set; }
    public float PlayerRadius { get; set; }
    public uint WallMask { get; set; }
    public float[] Origin { get; set; } = [0f, 0f];
    public int Width { get; set; }
    public int Depth { get; set; }
    public List<RoomFloorLevel> Levels { get; set; } = [];
}

public sealed class RoomFloorLevel
{
    public int Level { get; set; }
    public float Y { get; set; }
    public float MinY { get; set; }
    public float MaxY { get; set; }
    public bool HasStairs { get; set; }

    /// <summary>A walk from a door entry reaches a cell of this level (through <see cref="Joins"/> when the entry is on another level).</summary>
    public bool Reachable { get; set; } = true;
    public int WalkableCount { get; set; }
    public string Walkable { get; set; } = "";

    /// <summary>Where the player can step from this level onto another one (stairs and ramps).</summary>
    public List<RoomLevelJoin> Joins { get; set; } = [];

    /// <summary>
    /// Pairs of walkable cells <c>[ax, az, bx, bz]</c> that touch only at a corner and that a walk may
    /// cross diagonally (<see cref="FloorLevelLinks.FindDiagonalLinks(WalkGrid, Func{float, IReadOnlyList{CollisionWallSegment}})"/>).
    /// Absent when the level has none.
    /// </summary>
    [System.Text.Json.Serialization.JsonIgnore(Condition = System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull)]
    public List<int[]>? Diagonals { get; set; }
    public List<float[]> WallSegments { get; set; } = [];
}

public sealed class RoomLevelJoin
{
    public int Level { get; set; }

    /// <summary>Cells of this level next to a cell of <see cref="Level"/> at the same height (bitmap like <c>walkable</c>).</summary>
    public string Cells { get; set; } = "";
}

public sealed class RoomWallGroup
{
    public uint Mask { get; set; }
    public string Name { get; set; } = "";
    public int FaceCount { get; set; }
    public RoomBoundsDto Bounds { get; set; } = new();
}

public sealed class RoomEntryData
{
    public int Index { get; set; }
    public float[]? Pos { get; set; }
    public float[]? Rot { get; set; }
    public float? Heading { get; set; }
    public float? HeadingDeg { get; set; }
    public float[]? AltPos { get; set; }
    public float[]? AltRot { get; set; }
    public float[]? PartnerPos { get; set; }
    public float[]? PartnerRot { get; set; }
    public bool HasPrimary { get; set; }
    public bool HasAlt { get; set; }
    public bool HasPartner { get; set; }
    public bool DemoOnly { get; set; }
    public bool Walkable { get; set; }
    public int? FloorLevel { get; set; }
    public int[]? SnappedCell { get; set; }
    public float[]? SnappedPos { get; set; }
    public float? SnapDistance { get; set; }
    public string? Label { get; set; }
    public string? Character { get; set; }
    public string? Note { get; set; }
}

public sealed class RoomCameraData
{
    public int Index { get; set; }
    public int FloorId { get; set; }
    public string FloorLabel { get; set; } = "";
    public float[] Pos { get; set; } = [0f, 0f, 0f];
    public float[] Rot { get; set; } = [0f, 0f, 0f];
    public float[]? Target { get; set; }
    public bool FovFlag { get; set; }
    public float Dist { get; set; }
    public float Near { get; set; }
    public float Far { get; set; }
    public bool Scrolling { get; set; }
}

public sealed class RoomZoneData
{
    public int Index { get; set; }
    public bool Empty { get; set; }
    public float[]? Center { get; set; }
    public RoomBoundsDto? Bounds { get; set; }
    public List<RoomTriggerData> Triggers { get; set; } = [];
    public string? Label { get; set; }
    public string? Note { get; set; }
    public float[]? Approach { get; set; }
}

public sealed class RoomSimpleZoneData
{
    public int Index { get; set; }
    public bool Empty { get; set; }
    public float[]? Center { get; set; }
    public RoomBoundsDto? Bounds { get; set; }
}

public sealed class RoomTriggerData
{
    public int Trigger { get; set; }
    public uint Cond { get; set; }
    public string? CondName { get; set; }
    public string Kind { get; set; } = "";
    public bool Disabled { get; set; }
    public string? ZoneLayer { get; set; }
    public int? ZoneIndex { get; set; }
    public bool WildcardZone { get; set; }
    public bool ZoneOutOfRange { get; set; }
    public uint? CameraMask { get; set; }
    public int? EntryIndex { get; set; }
    public int? TriggerItemId { get; set; }
    public List<RoomTriggerDoorRef> Doors { get; set; } = [];
    public List<int> Keys { get; set; } = [];
    public List<int> ItemsChecked { get; set; } = [];
    public List<RoomTriggerItemRef> ItemsGiven { get; set; } = [];
    public List<RoomTriggerItemRef> ItemsRemoved { get; set; } = [];
    public List<int> FlagsRead { get; set; } = [];
    public List<int> FlagsSet { get; set; } = [];
    public string Character { get; set; } = "any";
    public int? SavePointId { get; set; }
}

public sealed class RoomTriggerDoorRef
{
    public string Target { get; set; } = "";
    public int TargetRoomId { get; set; }
    public int TargetEntry { get; set; }
    public string Opcode { get; set; } = "";
    public string Offset { get; set; } = "";
    public int Model { get; set; }
    public int Dir { get; set; }
    public int? Camera { get; set; }
    public bool TargetEntryResolved { get; set; }
    public bool TargetEntryDemoOnly { get; set; }
    public bool TargetEntryOutOfRange { get; set; }
}

public sealed class RoomTriggerItemRef
{
    public int Item { get; set; }
    public int Count { get; set; }
    public string Opcode { get; set; } = "";
    public string Offset { get; set; } = "";
}

public sealed class RoomDoorData
{
    public int DoorId { get; set; }
    public string Target { get; set; } = "";
    public int TargetRoomId { get; set; }
    public int TargetEntry { get; set; }
    public string Opcode { get; set; } = "";
    public int Model { get; set; }
    public int Dir { get; set; }
    public int? Camera { get; set; }
    public List<string> Offsets { get; set; } = [];
    public List<RoomDoorBinding> Bindings { get; set; } = [];
    public List<int> Keys { get; set; } = [];
    public List<int> ItemsChecked { get; set; } = [];
    public List<int> FlagsRead { get; set; } = [];
    public List<int> FlagsSet { get; set; } = [];
    public string Character { get; set; } = "any";
    public bool TargetEntryResolved { get; set; }
    public bool TargetEntryDemoOnly { get; set; }
    public bool TargetEntryOutOfRange { get; set; }
    public List<RoomDoorMapRef> MapNodes { get; set; } = [];
    public string? Label { get; set; }
    public string? Note { get; set; }
}

public sealed class RoomDoorBinding
{
    public int Trigger { get; set; }
    public uint Cond { get; set; }
    public string? CondName { get; set; }
    public string Kind { get; set; } = "";
    public string? ZoneLayer { get; set; }
    public int? Zone { get; set; }
    public int? EntryIndex { get; set; }
}

public sealed class RoomDoorMapRef
{
    public string Node { get; set; } = "";
    public string Target { get; set; } = "";
    public string? Kind { get; set; }
    public List<string> Requires { get; set; } = [];
}

public sealed class RoomPickupData
{
    public int Id { get; set; }
    public int Item { get; set; }
    public string? ItemName { get; set; }
    public int Amount { get; set; }
    public float[] Pos { get; set; } = [0f, 0f, 0f];
    public float[] RawPos { get; set; } = [0f, 0f, 0f];
    public float[] Rot { get; set; } = [0f, 0f, 0f];
    public int SpawnFlag { get; set; }
    public bool ScriptLinked { get; set; }
    public bool Placeholder { get; set; }
    public string MapLocation { get; set; } = "";
    public string? MapNode { get; set; }
    public bool Fixed { get; set; }
    public bool Optional { get; set; }
    public bool OnFloor { get; set; }
    public int? FloorLevel { get; set; }
    public int[]? SnappedCell { get; set; }
    public float[]? SnappedPos { get; set; }
    public float? SnapDistance { get; set; }
    public string? Label { get; set; }
    public string? Note { get; set; }
    public float[]? Approach { get; set; }
}

public sealed class RoomScriptPickupData
{
    public int Trigger { get; set; }
    public int MapLocationId { get; set; }
    public string MapLocation { get; set; } = "";
    public string? ZoneLayer { get; set; }
    public int? Zone { get; set; }
    public int Item { get; set; }
    public string? ItemName { get; set; }
    public int Count { get; set; }
    public string Opcode { get; set; } = "";
    public string Offset { get; set; } = "";
    public bool InMap { get; set; }
}

public sealed class RoomEnemyData
{
    public int Id { get; set; }
    public int Type { get; set; }
    public string TypeName { get; set; } = "";
    public float[] Pos { get; set; } = [0f, 0f, 0f];
    public float[] RawPos { get; set; } = [0f, 0f, 0f];
    public int EnemyFlag { get; set; }
    public int ActFlag { get; set; }
    public int DisplayFlag { get; set; }
    public int State { get; set; }
    public int Param { get; set; }
}

public sealed class RoomSaveData
{
    public int Id { get; set; }
    public int Trigger { get; set; }
    public string? ZoneLayer { get; set; }
    public int? Zone { get; set; }
    public float[]? Pos { get; set; }
    public int? FloorLevel { get; set; }
    public int[]? SnappedCell { get; set; }
    public float[]? SnappedPos { get; set; }
    public float? SnapDistance { get; set; }
    public string? Label { get; set; }
    public string? Note { get; set; }
    public float[]? Approach { get; set; }
}

public sealed class RoomItemBoxData
{
    public float[]? Pos { get; set; }
    public string? Label { get; set; }
    public string? Note { get; set; }
}
