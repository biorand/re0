using System.Buffers.Binary;
using System.Collections.Immutable;
using System.Globalization;
using System.Numerics;
using System.Text;
using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.Mt.Arc;
using IntelOrca.Biohazard.Mt.Arrange;
using IntelOrca.Biohazard.Mt.EventCollision;
using IntelOrca.Biohazard.Mt.EventScript;
using IntelOrca.Biohazard.Mt.Scene;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

/// <summary>
/// Where an item box stands in a room (biorand/re0#132): room-local position of the model's origin
/// (as in the arrange tables) and whether it is turned by 90 degrees.
/// </summary>
public sealed record ItemBoxPlacement(string Room, Vector3 Position, bool Turned)
{
    /// <summary>Half the box's length (model X) at <see cref="ItemBoxModel.DefaultScale"/>: 140 / 2 / 2.</summary>
    public const float HalfLength = 35;

    /// <summary>Half the box's depth (model Z, -50..41 at full size), rounded up: 25.</summary>
    public const float HalfDepth = 25;

    public float Yaw => Turned ? MathF.PI / 2 : 0;

    /// <summary>Room-local footprint (X, Z) of the box.</summary>
    public (Vector2 Min, Vector2 Max) Footprint
    {
        get
        {
            var half = Turned ? new Vector2(HalfDepth, HalfLength) : new Vector2(HalfLength, HalfDepth);
            var centre = new Vector2(Position.X, Position.Z);
            return (centre - half, centre + half);
        }
    }
}

/// <summary>
/// The <c>Box</c> item box mode: an RE1HD item box (<see cref="ItemBoxModel"/>) in every room with
/// a typewriter. Each box is an obstacle record in <c>arrange\locfix00</c>, an examine zone around it in
/// the room's event collision (<c>scene\event\&lt;room&gt;b</c>) and a trigger in the room script that
/// runs <c>save_point</c> with <see cref="BoxSavePointFlag"/> set, which the loader turns into opening the
/// box. The loader also keeps the characters out of the box (<see cref="ToSeedIni"/>). See the Item Box
/// Model wiki page.
/// </summary>
public static class ItemBoxRooms
{
    /// <summary>
    /// Set in the operand of a box's <c>save_point</c>: the loader opens the item box instead of the
    /// typewriter prompt. The other bits are the room's own save point (as its typewriter's).
    /// </summary>
    public const byte BoxSavePointFlag = 0x80;

    /// <summary>The examine zone reaches this far beyond the box on every side.</summary>
    public const float ExamineMargin = 10;

    /// <summary>Entity type of an obstacle (<c>uObstacle</c>) record.</summary>
    public const byte ObstacleEntityType = 0x70;

    /// <summary>Parameter byte 5 of the obstacle record: <c>0x08</c>, as on the game's fixed crates.</summary>
    public const byte ObstacleParam5 = 0x08;

    /// <summary>
    /// One box per typewriter room, by its base room; variants (<see cref="DoorTableRoom.Variants"/>) get the
    /// same box. Chosen beside a wall, away from doors, entries, items and other examine zones, without
    /// cutting a path; see the Item Box Model wiki page.
    /// </summary>
    public static readonly ImmutableArray<ItemBoxPlacement> Placements =
    [
        new("bt04", new Vector3(265, 0, 220), true),
        new("ch05", new Vector3(640, 0, 130), false),
        new("ch0d", new Vector3(220, 0, 305), false),
        new("ch0f", new Vector3(190, 0, 100), false),
        new("dm03", new Vector3(340, 0, 100), true),
        new("dm05", new Vector3(220, 0, 50), false),
        new("pl01", new Vector3(440, 475, 165), true),
        new("pl07", new Vector3(480, 0, 360), false),
        new("pl20", new Vector3(50, 0, 450), true),
        new("sh00", new Vector3(690, 0, 1200), true),
        new("sh0b", new Vector3(230, 0, 1200), false),
        new("tr04", new Vector3(165, 0, 180), true),
    ];

    /// <summary>The scene archives of a placement's room: the room and its variants.</summary>
    public static IReadOnlyList<string> GetSceneArcs(ItemBoxPlacement placement, DoorTable table) =>
        [.. (table.GetRoom(placement.Room) ?? throw new InvalidOperationException($"Unknown room {placement.Room}.")).SceneArcs];

    /// <summary>
    /// Adds one obstacle record per box room to <c>arrange\locfix00</c>, in the base room only: the game
    /// spawns a base room's records in its variants too (no vanilla variant has records of its own), so
    /// a record per variant would stack copies of the box.
    /// </summary>
    public static void AddObstacles(ArrangeFile.Builder locfix, IEnumerable<ItemBoxPlacement> placements)
    {
        foreach (var placement in placements)
        {
            locfix.GetOrAddRoom((ushort)RoomIds.GetIndex(placement.Room)).Entries.Add(new ArrangeBuilderEntry
            {
                EntityType = ObstacleEntityType,
                SubType = ItemBoxModel.ObstacleSubType,
                Param5 = ObstacleParam5,
                Position = placement.Position,
                Rotation = new Vector3(0, placement.Yaw, 0),
            });
        }
    }

    /// <summary>
    /// Adds the box to the scene archives of its room (by name, e.g. <c>tr04</c>, <c>tr1c</c>): an examine
    /// zone at the same index in every archive's <c>b</c> event collision (padded with empty zones), and
    /// one trigger in the shared room script. <paramref name="arcs"/> holds the archives to change, vanilla
    /// or already patched (doors); the changed ones are written back.
    /// </summary>
    public static void PatchSceneArcs(ItemBoxPlacement placement, DoorTable table, IDictionary<string, ArcFile> arcs)
    {
        var names = GetSceneArcs(placement, table);
        var baseScript = EventScriptSceneArc.ReadScript(arcs[placement.Room], placement.Room);
        var zoneIndex = GetFreeZoneIndex(baseScript, names.Select(name => GetEventCollision(arcs[name], name)));
        var (min, max) = placement.Footprint;
        min -= new Vector2(ExamineMargin);
        max += new Vector2(ExamineMargin);

        var script = AddExamineTrigger(baseScript, zoneIndex);
        foreach (var name in names)
        {
            var arc = arcs[name];
            if (!EventScriptSceneArc.TryReadScript(arc, placement.Room, out var copy) || copy == null || !copy.Data.Span.SequenceEqual(baseScript.Data.Span))
                throw new InvalidOperationException($"The {placement.Room} script in {name} differs from the one in {placement.Room}.");
            arc = EventScriptSceneArc.ReplaceScript(arc, placement.Room, script);

            var entry = EventCollisionFile.GetArchiveEntryPath(name, EventCollisionLayer.Event);
            var evc = GetEventCollision(arc, name);
            var builder = arc.ToBuilder();
            builder.Replace(builder.IndexOf(entry, EventCollisionFile.ResourceTypeHash),
                AddBoxZone(evc, zoneIndex, new Vector3(min.X, placement.Position.Y - 10, min.Y), new Vector3(max.X, placement.Position.Y + 10, max.Y)));
            arcs[name] = builder.ToArcFile();
        }
    }

    /// <summary>
    /// The first examine zone index that no event collision has and no examine trigger of the script
    /// names. Some scripts have triggers for zones their collision lacks (<c>pl07</c> examines zone 7, which
    /// shows the coffee pot message, but has zones 0 to 6 only); a box zone there would run both triggers.
    /// </summary>
    public static int GetFreeZoneIndex(EventScriptFile script, IEnumerable<EventCollisionFile> collisions)
    {
        var zones = collisions.Max(x => x.Zones.Count);
        var triggers = script.Triggers.Where(x => x.ConditionType == ExamineZoneCondition).Select(x => (int)x.Param1 + 1).DefaultIfEmpty(0).Max();
        return Math.Max(zones, triggers);
    }

    private static EventCollisionFile GetEventCollision(ArcFile arc, string name) =>
        EventCollisionFile.FromSceneArc(arc, name, EventCollisionLayer.Event);

    /// <summary>
    /// Adds a trigger "player examines zone <paramref name="zone"/>" that opens the lid, opens the item
    /// box with <c>save_point (id | 0x80)</c> (the id of the script's own typewriter), then closes the lid.
    /// Instructions are only added at the end:
    /// <code>
    /// PlayerPause; CharPause                       ; the characters wait for the lid, as in tr03
    /// anim_settype2 0x70, box, close, 0, 0, 61     ; only makes "close" the current motion (see below)
    /// anim_settype2 0x70, box, open, 0, 0, 0
    /// anim_WaitType 0x70, box
    /// CharContinue; PlayerContinue
    /// save_point id | 0x80                         ; the box screen; the script goes on when it closes
    /// anim_settype2 0x70, box, close, 0, 0, 0
    /// exit
    /// </code>
    /// <c>anim_settype2</c> (handler <c>0x579A90</c>) does nothing when the obstacle's current motion
    /// (<c>unit+0x4A4</c>) is the one asked for, and a new obstacle's is 0, <see cref="ItemBoxModel.OpenMotion"/>
    /// (shown at its first frame, closed). So the first time the box is examined, "open" would be ignored and
    /// <c>anim_WaitType</c> would wait forever; asking for "close" just before makes "open" a change. Both run
    /// in the same frame, so the close motion is never seen.
    /// </summary>
    public static EventScriptFile AddExamineTrigger(EventScriptFile script, int zone)
    {
        var savePoints = script.Instructions.Where(x => x.Opcode == EventScriptOpcode.save_point).Select(x => (byte)x.GetOperandValue(0)).Distinct().ToArray();
        if (savePoints.Length != 1)
            throw new InvalidOperationException($"Expected one typewriter save point in the script, found {savePoints.Length}.");
        var builder = script.ToBuilder();
        var first = new EventScriptBuilderInstruction(EventScriptOpcode.PlayerPause);
        builder.Instructions.Add(first);
        builder.Instructions.Add(new EventScriptBuilderInstruction(EventScriptOpcode.CharPause));
        builder.Instructions.Add(PlayMotion(ItemBoxModel.CloseMotion, ItemBoxModel.CloseMotionLastFrame));
        builder.Instructions.Add(PlayMotion(ItemBoxModel.OpenMotion, 0));
        builder.Instructions.Add(EventScriptBuilderInstruction.Create(EventScriptOpcode.anim_WaitType, (uint)ObstacleEntityType, ItemBoxModel.ObstacleSubType));
        builder.Instructions.Add(new EventScriptBuilderInstruction(EventScriptOpcode.CharContinue));
        builder.Instructions.Add(new EventScriptBuilderInstruction(EventScriptOpcode.PlayerContinue));
        builder.Instructions.Add(EventScriptBuilderInstruction.Create(EventScriptOpcode.save_point, (byte)(savePoints[0] | BoxSavePointFlag)));
        builder.Instructions.Add(PlayMotion(ItemBoxModel.CloseMotion, 0));
        builder.Instructions.Add(new EventScriptBuilderInstruction(EventScriptOpcode.exit));
        builder.Triggers.Add(new EventScriptBuilderTrigger { ConditionType = ExamineZoneCondition, Param1 = (uint)zone, Target = first });
        return builder.ToEventScriptFile();

        static EventScriptBuilderInstruction PlayMotion(ushort motion, float frame) =>
            EventScriptBuilderInstruction.Create(EventScriptOpcode.anim_settype2, ObstacleEntityType, ItemBoxModel.ObstacleSubType, motion, (ushort)0, 0f, frame);
    }

    /// <summary>Trigger condition 2: the player examines a zone of the <c>b</c> event collision.</summary>
    public const uint ExamineZoneCondition = 2;

    /// <summary>
    /// The event collision with empty zones up to <paramref name="index"/> and a box zone (12 triangles)
    /// from <paramref name="min"/> to <paramref name="max"/> at it.
    /// </summary>
    public static byte[] AddBoxZone(EventCollisionFile file, int index, Vector3 min, Vector3 max)
    {
        if (index < file.Zones.Count)
            throw new ArgumentOutOfRangeException(nameof(index), "The zone index is taken.");
        var zones = file.Zones.Select(z => (IReadOnlyList<EventCollisionTriangle>)z.Triangles).ToList();
        while (zones.Count < index)
            zones.Add([]);
        zones.Add(CreateBox(min, max));
        return WriteEventCollision(file, zones);
    }

    /// <summary>The 12 triangles of an axis-aligned box, two per face.</summary>
    public static EventCollisionTriangle[] CreateBox(Vector3 min, Vector3 max)
    {
        Vector3 V(int i) => new((i & 1) == 0 ? min.X : max.X, (i & 2) == 0 ? min.Y : max.Y, (i & 4) == 0 ? min.Z : max.Z);
        int[][] faces = [[0, 1, 3, 2], [4, 6, 7, 5], [0, 4, 5, 1], [2, 3, 7, 6], [0, 2, 6, 4], [1, 5, 7, 3]];
        var result = new List<EventCollisionTriangle>();
        foreach (var f in faces)
        {
            result.Add(new EventCollisionTriangle(V(f[0]), V(f[1]), V(f[2])));
            result.Add(new EventCollisionTriangle(V(f[0]), V(f[2]), V(f[3])));
        }
        return [.. result];
    }

    /// <summary>
    /// Writes an event collision file (XFS 15.1) with the header and schema of <paramref name="template"/>
    /// and the given zones. The data is the root (<c>rEventCollision</c>, object 0), its <c>MtArray</c>
    /// (object 1) and one <c>EventCollisionDataMesh</c> per zone (objects 2..), each
    /// <c>u16 class*2+1, u16 id, u32 size</c> then per property <c>u32 count</c> and the values.
    /// </summary>
    public static byte[] WriteEventCollision(EventCollisionFile template, IReadOnlyList<IReadOnlyList<EventCollisionTriangle>> zones)
    {
        var source = template.Data.Span;
        var schemaEnd = 0x18 + BinaryPrimitives.ReadInt32LittleEndian(source[0x14..]);
        var classes = template.Xfs.Classes;
        int ClassIndex(uint hash)
        {
            for (var i = 0; i < classes.Count; i++)
            {
                if (classes[i].TypeHash == hash)
                    return i;
            }
            throw new InvalidDataException($"The event collision has no class 0x{hash:X8}.");
        }
        var rootClass = ClassIndex(EventCollisionFile.RootTypeHash);
        var arrayClass = ClassIndex(EventCollisionFile.MtArrayTypeHash);
        var meshClass = ClassIndex(EventCollisionFile.MeshTypeHash);

        var mesh = new List<byte[]>();
        for (var z = 0; z < zones.Count; z++)
        {
            var triangles = zones[z];
            var data = new byte[8 + 4 + triangles.Count * EventCollisionTriangle.WireSize];
            WriteHeader(data, meshClass, 2 + z);
            BinaryPrimitives.WriteInt32LittleEndian(data.AsSpan(8), triangles.Count);
            for (var t = 0; t < triangles.Count; t++)
            {
                var span = data.AsSpan(12 + t * EventCollisionTriangle.WireSize, EventCollisionTriangle.WireSize);
                foreach (var (v, i) in new[] { triangles[t].A, triangles[t].B, triangles[t].C }.Select((v, i) => (v, i)))
                {
                    BinaryPrimitives.WriteSingleLittleEndian(span[(i * 16)..], v.X);
                    BinaryPrimitives.WriteSingleLittleEndian(span[(i * 16 + 4)..], v.Y);
                    BinaryPrimitives.WriteSingleLittleEndian(span[(i * 16 + 8)..], v.Z);
                }
            }
            mesh.Add(data);
        }

        // MtArray: mAutoDelete (bool), mpArray (class refs).
        var arrayData = new byte[8 + 4 + 1 + 4 + mesh.Sum(x => x.Length)];
        WriteHeader(arrayData, arrayClass, 1);
        BinaryPrimitives.WriteInt32LittleEndian(arrayData.AsSpan(8), 1);
        arrayData[12] = (byte)(template.AutoDelete ? 1 : 0);
        BinaryPrimitives.WriteInt32LittleEndian(arrayData.AsSpan(13), mesh.Count);
        var p = 17;
        foreach (var m in mesh)
        {
            m.CopyTo(arrayData, p);
            p += m.Length;
        }

        // Root: mData (the MtArray), mQuality (s32).
        var rootData = new byte[8 + 4 + arrayData.Length + 4 + 4];
        WriteHeader(rootData, rootClass, 0);
        BinaryPrimitives.WriteInt32LittleEndian(rootData.AsSpan(8), 1);
        arrayData.CopyTo(rootData, 12);
        BinaryPrimitives.WriteInt32LittleEndian(rootData.AsSpan(12 + arrayData.Length), 1);
        BinaryPrimitives.WriteInt32LittleEndian(rootData.AsSpan(16 + arrayData.Length), template.Quality);

        var result = new byte[schemaEnd + rootData.Length];
        source[..schemaEnd].CopyTo(result);
        BinaryPrimitives.WriteInt32LittleEndian(result.AsSpan(0x08), 2 + mesh.Count); // object count
        rootData.CopyTo(result, schemaEnd);
        return result;

        static void WriteHeader(byte[] data, int classIndex, int id)
        {
            BinaryPrimitives.WriteUInt16LittleEndian(data, (ushort)(classIndex * 2 + 1));
            BinaryPrimitives.WriteUInt16LittleEndian(data.AsSpan(2), (ushort)id);
            BinaryPrimitives.WriteInt32LittleEndian(data.AsSpan(4), data.Length - 4);
        }
    }

    /// <summary>
    /// <c>box=</c> lines of <c>seed.ini</c> for the loader, one per box room and variant: the engine room
    /// id and the box's footprint in world coordinates (room-local plus the scene's translation),
    /// <c>box=&lt;room&gt;,&lt;minX&gt;,&lt;minZ&gt;,&lt;maxX&gt;,&lt;maxZ&gt;,&lt;minY&gt;,&lt;maxY&gt;</c>.
    /// The loader keeps characters out of it while their feet are between minY and maxY.
    /// </summary>
    public static string ToSeedIni(IEnumerable<ItemBoxPlacement> placements, DoorTable table, Func<string, ArcFile> readSceneArc)
    {
        var sb = new StringBuilder();
        foreach (var placement in placements)
        {
            var (min, max) = placement.Footprint;
            foreach (var name in GetSceneArcs(placement, table))
            {
                var t = new SceneFile(GetSceneData(readSceneArc(name), name)).Translation;
                var y = placement.Position.Y + t.Y;
                sb.Append(string.Create(CultureInfo.InvariantCulture,
                    $"box={RoomIds.GetIndex(name)},{min.X + t.X},{min.Y + t.Z},{max.X + t.X},{max.Y + t.Z},{y - 20},{y + 60}\n"));
            }
        }
        return sb.ToString();
    }

    private static readonly uint SceneTypeHash = ArcResourceTypes.GetHash("bscn");

    private static ReadOnlyMemory<byte> GetSceneData(ArcFile arc, string name)
    {
        var path = $@"scene\{name}";
        for (var i = 0; i < arc.Count; i++)
        {
            if (string.Equals(arc[i].Path, path, StringComparison.OrdinalIgnoreCase) && arc[i].TypeHash == SceneTypeHash)
                return arc.GetFileData(i);
        }
        throw new InvalidDataException($"{name}.arc has no {path}.bscn.");
    }
}
