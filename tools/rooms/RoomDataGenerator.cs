using System.Numerics;
using System.Text;
using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using IntelOrca.Biohazard.Mt.Arc;
using IntelOrca.Biohazard.Mt.Arrange;
using IntelOrca.Biohazard.Mt.Collision;
using IntelOrca.Biohazard.Mt.EventCollision;
using IntelOrca.Biohazard.Mt.EventScript;
using IntelOrca.Biohazard.Mt.Scene;
using MtRoomCollision = IntelOrca.Biohazard.Mt.Collision.RoomCollision;

namespace IntelOrca.Biohazard.BioRand.RE0.Rooms;

public sealed class RoomDataBundle
{
    public required RoomDataIndex Index { get; init; }
    public required IReadOnlyList<RoomDataDocument> Rooms { get; init; }
    public required IReadOnlyList<string> Warnings { get; init; }
    public required IReadOnlyList<string> Errors { get; init; }
}

/// <summary>
/// Generates deterministic <c>data/rooms/&lt;scene&gt;.json</c> and <c>data/rooms/index.json</c> files
/// by joining <c>.bscn</c>, <c>*a.sbc</c>, <c>*.evc2</c>, <c>.bes2</c>, <c>bgchange.bct2</c>,
/// <c>maploc.arc</c>, <c>loctbl0100</c>, <c>map.json</c>, and <c>map.draft.json</c>.
/// </summary>
public sealed class RoomDataGenerator
{
    public const int FormatVersion = 1;
    public const float PlaceholderHeight = 5000f;
    public const float PickupFloorReach = 150f;

    /// <summary>
    /// The farthest a reachable stand cell may be from an item for the item to snap to it. Items on
    /// tables lie up to 92 units from the floor beside them (tr05/5).
    /// </summary>
    public const float StandCellReach = 100f;

    private static readonly string[] GameplayPrefixes = ["tr", "sh", "dm", "ch", "bt", "pl"];
    private static readonly UTF8Encoding Utf8NoBom = new(encoderShouldEmitUTF8Identifier: false);

    private readonly Map _map;
    private readonly DoorTable _doorTable;

    public RoomDataGenerator(Map? map = null, DoorTable? doorTable = null)
    {
        _map = map ?? Map.LoadEmbedded();
        _doorTable = doorTable ?? DoorTable.LoadEmbedded();
    }

    public RoomDataBundle Generate(
        string gamePath,
        RoomDataOverrides? overrides = null,
        IReadOnlyCollection<string>? roomFilter = null)
    {
        if (string.IsNullOrWhiteSpace(gamePath))
            throw new ArgumentException("Game path is required.", nameof(gamePath));
        if (!Directory.Exists(gamePath))
            throw new DirectoryNotFoundException($"Game directory not found: {gamePath}");

        var sceneArcDir = ModBuilder.GetNativePath(gamePath, DoorScriptPatcher.SceneArcDirectory);
        if (!Directory.Exists(sceneArcDir))
            throw new DirectoryNotFoundException($"Scene archive directory not found: {sceneArcDir}");

        var bgChange = BgChangeTable.LoadFromGame(gamePath);
        var mapLocArc = MapLocateFile.OpenArc(gamePath);
        var loctbl = LoadLoctbl(gamePath);

        var arcFiles = Directory.GetFiles(sceneArcDir, "*.arc", SearchOption.TopDirectoryOnly)
            .OrderBy(p => p, StringComparer.OrdinalIgnoreCase)
            .ToArray();

        var loadedArcs = new Dictionary<string, ArcFile>(StringComparer.Ordinal);
        var loadedScenesByCode = new Dictionary<string, SceneFile>(StringComparer.Ordinal);
        var loadedScenesById = new Dictionary<ushort, SceneFile>();

        foreach (var arcPath in arcFiles)
        {
            var sceneCode = Path.GetFileNameWithoutExtension(arcPath).ToLowerInvariant();
            if (!IsGameplaySceneCode(sceneCode))
                continue;

            var roomId = (ushort)RoomIds.GetIndex(sceneCode);
            var arc = new ArcFile(File.ReadAllBytes(arcPath));
            loadedArcs[sceneCode] = arc;

            var bscnIdx = arc.IndexOf($"scene\\{sceneCode}", RoomTriggerJoin.SceneResourceTypeHash);
            if (bscnIdx == -1)
                throw new InvalidDataException($"Missing scene\\{sceneCode}.bscn in {arcPath}.");

            var scene = new SceneFile(arc.GetFileData(bscnIdx));
            loadedScenesByCode[sceneCode] = scene;
            loadedScenesById[roomId] = scene;
        }

        SceneFile? ResolveTargetScene(ushort targetRoomId) =>
            loadedScenesById.TryGetValue(targetRoomId, out var scene) ? scene : null;

        var selectedCodes = loadedArcs.Keys
            .OrderBy(RoomIds.GetIndex)
            .Where(code => roomFilter == null || roomFilter.Count == 0 || roomFilter.Contains(code))
            .ToArray();

        if (roomFilter != null)
        {
            foreach (var requested in roomFilter.OrderBy(x => x, StringComparer.Ordinal))
            {
                if (!loadedArcs.ContainsKey(requested))
                    throw new ArgumentException($"Unknown gameplay scene code '{requested}'.", nameof(roomFilter));
            }
        }

        var warnings = new List<string>();
        var errors = new List<string>();
        var documents = new Dictionary<string, RoomDataDocument>(StringComparer.Ordinal);
        var walkGrids = new Dictionary<string, WalkGrid>(StringComparer.Ordinal);

        foreach (var sceneCode in selectedCodes)
        {
            var isVariant = bgChange.TryGetVariant(sceneCode, out var baseCode, out var variantFlag);
            var scriptStem = isVariant ? baseCode : sceneCode;
            var baseRoomId = RoomIds.GetIndex(scriptStem);
            var sceneId = RoomIds.GetIndex(sceneCode);

            var sceneArc = loadedArcs[sceneCode];
            var scene = loadedScenesByCode[sceneCode];
            var collision = MtRoomCollision.FromSceneArc(sceneArc, sceneCode);
            var walkGrid = collision.BuildWalkGrid(
                MtRoomCollision.DefaultCellSize,
                MtRoomCollision.DefaultPlayerRadius,
                MtRoomCollision.PrimaryWallMask,
                MtRoomCollision.DefaultFloorMask,
                MtRoomCollision.DefaultLevelHeightTolerance);
            walkGrids[sceneCode] = walkGrid;

            var mloc = MapLocateFile.FromArc(mapLocArc, sceneCode);
            var joined = RoomTriggerJoin.FromSceneArc(
                sceneArc,
                sceneCode,
                scriptStem: scriptStem,
                targetSceneResolver: ResolveTargetScene);

            var doc = BuildRoomDocument(
                sceneCode,
                sceneId,
                isVariant ? baseCode : null,
                isVariant ? variantFlag : null,
                scriptStem,
                baseRoomId,
                scene,
                collision,
                walkGrid,
                mloc,
                joined,
                bgChange,
                loctbl,
                loadedScenesByCode,
                errors);

            documents[sceneCode] = doc;
        }

        if (overrides != null && overrides.Rooms.Count > 0)
        {
            if (roomFilter == null || roomFilter.Count == 0)
            {
                errors.AddRange(overrides.Apply(documents, walkGrids));
            }
            else
            {
                var filteredOverrides = new RoomDataOverrides { Format = overrides.Format };
                foreach (var (k, v) in overrides.Rooms)
                {
                    if (documents.ContainsKey(k))
                        filteredOverrides.Rooms[k] = v;
                }
                errors.AddRange(filteredOverrides.Apply(documents, walkGrids));
            }
        }

        var orderedDocs = documents.Values.OrderBy(d => d.RoomId).ToList();
        var index = BuildIndex(orderedDocs);
        return new RoomDataBundle
        {
            Index = index,
            Rooms = orderedDocs,
            Warnings = warnings,
            Errors = errors,
        };
    }

    public static void WriteOutput(RoomDataBundle bundle, string outputDirectory, bool writeIndex = true)
    {
        Directory.CreateDirectory(outputDirectory);
        foreach (var room in bundle.Rooms)
        {
            var path = Path.Combine(outputDirectory, $"{room.Id}.json");
            File.WriteAllText(path, RoomDataJson.SerializeRoom(room), Utf8NoBom);
        }

        if (writeIndex)
        {
            var indexPath = Path.Combine(outputDirectory, "index.json");
            File.WriteAllText(indexPath, RoomDataJson.SerializeIndex(bundle.Index), Utf8NoBom);
        }
    }

    public static IReadOnlyList<string> CheckOutput(RoomDataBundle bundle, string outputDirectory, bool checkIndex = true)
    {
        var mismatches = new List<string>();
        foreach (var room in bundle.Rooms)
        {
            var path = Path.Combine(outputDirectory, $"{room.Id}.json");
            var expected = RoomDataJson.SerializeRoom(room);
            if (!File.Exists(path))
            {
                mismatches.Add($"Missing {path}");
                continue;
            }
            var actual = File.ReadAllText(path, Utf8NoBom);
            if (!TextCompare.SameText(actual, expected))
                mismatches.Add($"Differs: {path}");
        }

        if (checkIndex)
        {
            var indexPath = Path.Combine(outputDirectory, "index.json");
            var expectedIndex = RoomDataJson.SerializeIndex(bundle.Index);
            if (!File.Exists(indexPath))
                mismatches.Add($"Missing {indexPath}");
            else if (!TextCompare.SameText(File.ReadAllText(indexPath, Utf8NoBom), expectedIndex))
                mismatches.Add($"Differs: {indexPath}");
        }

        return mismatches;
    }

    private RoomDataDocument BuildRoomDocument(
        string sceneCode,
        int sceneId,
        string? baseCode,
        int? variantFlag,
        string scriptStem,
        int baseRoomId,
        SceneFile scene,
        MtRoomCollision collision,
        WalkGrid walkGrid,
        MapLocateFile mloc,
        RoomTriggerJoinResult joined,
        BgChangeTable bgChange,
        ArrangeFile loctbl,
        IReadOnlyDictionary<string, SceneFile> loadedScenesByCode,
        List<string> errors)
    {
        var mapRoomsForBase = _map.Rooms.Values
            .Where(r => string.Equals(r.GameId, scriptStem, StringComparison.Ordinal))
            .OrderBy(r => r.Key, StringComparer.Ordinal)
            .ToArray();
        var primaryMapRoom = mapRoomsForBase.FirstOrDefault(r => r.Key == scriptStem) ?? mapRoomsForBase.FirstOrDefault();

        var baseName = primaryMapRoom?.Name ?? sceneCode;
        var roomName = baseCode == null ? baseName : $"{baseName} (variant {sceneCode})";

        var tags = mapRoomsForBase
            .SelectMany(r => r.Tags)
            .Distinct(StringComparer.Ordinal)
            .ToList();
        if (baseCode != null && !tags.Contains("variant", StringComparer.Ordinal))
            tags.Add("variant");

        var variants = baseCode != null
            ? []
            : bgChange.GetRulesForBase(sceneCode)
                .Select(r => new RoomVariantRef
                {
                    Scene = r.VariantCode,
                    Flag = r.FlagId,
                    HasSceneArc = loadedScenesByCode.ContainsKey(r.VariantCode),
                    Self = r.IsSelfRule,
                })
                .ToList();

        var notes = new List<string>();
        if (baseCode != null && loadedScenesByCode.TryGetValue(baseCode, out var baseScene) &&
            scene.Entries.Count != baseScene.Entries.Count)
        {
            notes.Add($"variant has {scene.Entries.Count} entries vs base {baseCode} ({baseScene.Entries.Count})");
        }

        var entries = BuildEntries(scene, walkGrid);
        var joins = FloorLevelLinks.ComputeJoins(walkGrid);
        var diagonals = FloorLevelLinks.FindDiagonalLinks(collision, walkGrid);
        var reachable = FloorLevelLinks.ComputeReachable(
            walkGrid,
            joins,
            entries
                .Where(e => e.HasPrimary && !e.DemoOnly && e.FloorLevel.HasValue && e.SnappedCell is { Length: 2 })
                .Select(e => (e.FloorLevel!.Value, e.SnappedCell![0], e.SnappedCell[1])),
            diagonals);
        // Items and save points are taken from where the player can stand, so a table top or a
        // counter no stairs reach is not their floor.
        var standGrid = FloorLevelLinks.OnlyReachable(walkGrid, reachable);
        var floor = BuildFloorData(collision, walkGrid, joins, diagonals, reachable.Select(cells => cells.Any(c => c)).ToArray());
        var walls = BuildWalls(collision);
        var cameras = BuildCameras(sceneCode, scene, mloc, errors);

        var zones = BuildJoinedZones(joined.EventZones, notes);
        var cameraZones = BuildJoinedZones(joined.CameraZones, notes);
        var footstepZones = BuildSimpleZones(joined.FootstepZones, EventCollisionLayer.Footstep, notes);
        var noDropZones = BuildSimpleZones(joined.NoDropZones, EventCollisionLayer.NoDrop, notes);
        var unboundTriggers = joined.UnboundTriggers.Select(ConvertTrigger).ToList();

        CollectTriggerNotes(joined, notes);

        var doors = BuildDoors(scriptStem, joined, mapRoomsForBase, notes, errors);
        var (pickups, enemies) = BuildArrangeData(scriptStem, baseRoomId, loctbl, standGrid, walkGrid, mapRoomsForBase, notes);
        var scriptPickups = BuildScriptPickups(scriptStem, joined, mapRoomsForBase);
        var save = BuildSaveData(joined, standGrid, walkGrid);

        return new RoomDataDocument
        {
            Format = FormatVersion,
            Id = sceneCode,
            RoomId = sceneId,
            Base = baseCode,
            VariantFlag = variantFlag,
            Variants = variants,
            Name = roomName,
            Tags = tags,
            Translation = RoomDataJson.ToCoordArray(scene.Translation),
            Bounds = new RoomBoundsDto
            {
                Min = RoomDataJson.ToCoordArray(collision.Bounds.Min),
                Max = RoomDataJson.ToCoordArray(collision.Bounds.Max),
            },
            Floor = floor,
            Walls = walls,
            Entries = entries,
            Cameras = cameras,
            Zones = zones,
            CameraZones = cameraZones,
            FootstepZones = footstepZones,
            NoDropZones = noDropZones,
            UnboundTriggers = unboundTriggers,
            Doors = doors,
            Pickups = pickups,
            ScriptPickups = scriptPickups,
            Enemies = enemies,
            Save = save,
            ItemBox = null,
            Notes = notes,
        };
    }

    private static RoomFloorData BuildFloorData(MtRoomCollision collision, WalkGrid walkGrid, bool[][][] joins, List<DiagonalLink>[] diagonals, bool[] reachable)
    {
        var exportedLevels = collision.GetFloorLevels();
        var levels = new List<RoomFloorLevel>(walkGrid.Levels.Count);
        for (var i = 0; i < walkGrid.Levels.Count; i++)
        {
            var gridLevel = walkGrid.Levels[i];
            var meta = exportedLevels[i];
            var wallSegments = collision.GetWallSegments(gridLevel.Y, MtRoomCollision.PrimaryWallMask)
                .Select(s => new[]
                {
                    RoomDataJson.RoundCoord(s.Ax),
                    RoomDataJson.RoundCoord(s.Az),
                    RoomDataJson.RoundCoord(s.Bx),
                    RoomDataJson.RoundCoord(s.Bz),
                })
                .ToList();

            levels.Add(new RoomFloorLevel
            {
                Level = gridLevel.Level,
                Y = RoomDataJson.RoundCoord(gridLevel.Y),
                MinY = RoomDataJson.RoundCoord(meta.MinY),
                MaxY = RoomDataJson.RoundCoord(meta.MaxY),
                HasStairs = meta.HasStairs,
                Reachable = reachable[i],
                WalkableCount = gridLevel.WalkableCellCount,
                Walkable = gridLevel.WalkableBase64,
                Joins = joins[i]
                    .Select((cells, other) => (cells, other))
                    .Where(j => j.cells.Any(c => c))
                    .Select(j => new RoomLevelJoin { Level = j.other, Cells = FloorLevelLinks.ToBase64(j.cells) })
                    .ToList(),
                Diagonals = diagonals[i].Count == 0 ? null : [.. diagonals[i].Select(d => new[] { d.Ax, d.Az, d.Bx, d.Bz })],
                WallSegments = wallSegments,
            });
        }

        return new RoomFloorData
        {
            CellSize = RoomDataJson.RoundCoord(walkGrid.CellSize),
            PlayerRadius = RoomDataJson.RoundCoord(walkGrid.PlayerRadius),
            WallMask = walkGrid.WallMask,
            Origin = [RoomDataJson.RoundCoord(walkGrid.OriginX), RoomDataJson.RoundCoord(walkGrid.OriginZ)],
            Width = walkGrid.Width,
            Depth = walkGrid.Depth,
            Levels = levels,
        };
    }

    private static List<RoomWallGroup> BuildWalls(MtRoomCollision collision) =>
        collision.GetWallGroups(uint.MaxValue)
            .Select(g => new RoomWallGroup
            {
                Mask = g.Mask,
                Name = GetWallMaskName(g.Mask),
                FaceCount = g.Triangles.Count,
                Bounds = ComputeBounds(g.Triangles),
            })
            .ToList();

    private static RoomBoundsDto ComputeBounds(IReadOnlyList<CollisionTriangle> triangles)
    {
        if (triangles.Count == 0)
            return new RoomBoundsDto();

        var min = triangles[0].V0;
        var max = triangles[0].V0;
        foreach (var t in triangles)
        {
            min = Vector3.Min(min, Vector3.Min(t.V0, Vector3.Min(t.V1, t.V2)));
            max = Vector3.Max(max, Vector3.Max(t.V0, Vector3.Max(t.V1, t.V2)));
        }

        return new RoomBoundsDto
        {
            Min = RoomDataJson.ToCoordArray(min),
            Max = RoomDataJson.ToCoordArray(max),
        };
    }

    private static List<RoomEntryData> BuildEntries(SceneFile scene, WalkGrid walkGrid)
    {
        var result = new List<RoomEntryData>(scene.Entries.Count);
        foreach (var entry in scene.Entries)
        {
            var snap = entry.HasPrimaryPosition
                ? WalkGridSnap.SnapPoint(walkGrid, entry.Position, preferFloorAtOrBelow: false)
                : default;

            result.Add(new RoomEntryData
            {
                Index = entry.Index,
                Pos = entry.HasPrimaryPosition ? RoomDataJson.ToCoordArray(entry.Position) : null,
                Rot = entry.HasPrimaryPosition ? RoomDataJson.ToAngleArray(entry.Rotation) : null,
                Heading = entry.HasPrimaryPosition ? RoomDataJson.RoundAngle(entry.HeadingRadians) : null,
                HeadingDeg = entry.HasPrimaryPosition ? RoomDataJson.RoundCoord(entry.HeadingDegrees) : null,
                AltPos = entry.HasAlternatePosition ? RoomDataJson.ToCoordArray(entry.Trans1) : null,
                AltRot = entry.HasAlternatePosition ? RoomDataJson.ToAngleArray(entry.Rot1) : null,
                PartnerPos = entry.HasPartnerPosition ? RoomDataJson.ToCoordArray(entry.PartnerPosition) : null,
                PartnerRot = entry.HasPartnerPosition ? RoomDataJson.ToAngleArray(entry.PartnerRotation) : null,
                HasPrimary = entry.HasPrimaryPosition,
                HasAlt = entry.HasAlternatePosition,
                HasPartner = entry.HasPartnerPosition,
                DemoOnly = entry.IsDemoOnly,
                Walkable = snap.DirectWalkable,
                FloorLevel = snap.FloorLevel,
                SnappedCell = snap.SnappedCell,
                SnappedPos = snap.SnappedPos?.Select(RoomDataJson.RoundCoord).ToArray(),
                SnapDistance = snap.SnapDistance is float d ? RoomDataJson.RoundCoord(d) : null,
            });
        }
        return result;
    }

    private static List<RoomCameraData> BuildCameras(
        string sceneCode,
        SceneFile scene,
        MapLocateFile mloc,
        List<string> errors)
    {
        if (scene.Cameras.Count != mloc.FloorIds.Count)
        {
            errors.Add($"{sceneCode}: camera count ({scene.Cameras.Count}) does not match .mloc cut count ({mloc.FloorIds.Count}).");
        }

        var result = new List<RoomCameraData>(scene.Cameras.Count);
        for (var i = 0; i < scene.Cameras.Count; i++)
        {
            var cam = scene.Cameras[i];
            var floorId = i < mloc.FloorIds.Count ? mloc.FloorIds[i] : cam.MapNo;
            if (i < mloc.FloorIds.Count && cam.MapNo != floorId)
            {
                errors.Add($"{sceneCode}: camera {i} MapNo ({cam.MapNo}) differs from .mloc floorId ({floorId}).");
            }

            result.Add(new RoomCameraData
            {
                Index = cam.Index,
                FloorId = floorId,
                FloorLabel = MapLocateFile.GetFloorLabel(floorId),
                Pos = RoomDataJson.ToCoordArray(cam.Position),
                Rot = RoomDataJson.ToAngleArray(cam.Rotation),
                Target = null,
                FovFlag = cam.FovFlag,
                Dist = RoomDataJson.RoundAngle(cam.Distance),
                Near = RoomDataJson.RoundAngle(cam.Near),
                Far = RoomDataJson.RoundCoord(cam.Far),
                Scrolling = cam.Scroll.IsScrolling,
            });
        }
        return result;
    }

    private static List<RoomZoneData> BuildJoinedZones(IReadOnlyList<JoinedEventZone> joinedZones, List<string> notes)
    {
        var result = new List<RoomZoneData>(joinedZones.Count);
        foreach (var jz in joinedZones)
        {
            var zone = jz.Zone;
            if (zone.IsEmpty)
            {
                var suffix = EventCollisionLayers.GetSuffix(jz.Layer);
                notes.Add($"empty zone {suffix}[{zone.Index}]");
            }

            result.Add(new RoomZoneData
            {
                Index = zone.Index,
                Empty = zone.IsEmpty,
                Center = zone.IsEmpty ? null : RoomDataJson.ToCoordArray(zone.Center),
                Bounds = zone.IsEmpty ? null : new RoomBoundsDto
                {
                    Min = RoomDataJson.ToCoordArray(zone.Bounds.Min),
                    Max = RoomDataJson.ToCoordArray(zone.Bounds.Max),
                },
                Triggers = jz.Triggers.Select(ConvertTrigger).ToList(),
            });
        }
        return result;
    }

    private static List<RoomSimpleZoneData> BuildSimpleZones(
        IReadOnlyList<EventCollisionZone> zones,
        EventCollisionLayer layer,
        List<string> notes)
    {
        var result = new List<RoomSimpleZoneData>(zones.Count);
        foreach (var zone in zones)
        {
            if (zone.IsEmpty)
            {
                var suffix = EventCollisionLayers.GetSuffix(layer);
                notes.Add($"empty zone {suffix}[{zone.Index}]");
            }

            result.Add(new RoomSimpleZoneData
            {
                Index = zone.Index,
                Empty = zone.IsEmpty,
                Center = zone.IsEmpty ? null : RoomDataJson.ToCoordArray(zone.Center),
                Bounds = zone.IsEmpty ? null : new RoomBoundsDto
                {
                    Min = RoomDataJson.ToCoordArray(zone.Bounds.Min),
                    Max = RoomDataJson.ToCoordArray(zone.Bounds.Max),
                },
            });
        }
        return result;
    }

    private static RoomTriggerData ConvertTrigger(JoinedTrigger joinedTrigger)
    {
        var a = joinedTrigger.Analysis;
        return new RoomTriggerData
        {
            Trigger = a.TriggerIndex,
            Cond = a.ConditionType,
            CondName = EventScriptConditionType.GetName(a.ConditionType),
            Kind = EventScriptTriggerKinds.GetName(a.Kind),
            Disabled = a.IsDisabled,
            ZoneLayer = a.ZoneLayer.HasValue ? EventCollisionLayers.GetSuffix(a.ZoneLayer.Value).ToString() : null,
            ZoneIndex = a.ZoneIndex,
            WildcardZone = a.IsWildcardZone,
            ZoneOutOfRange = joinedTrigger.IsZoneOutOfRange,
            CameraMask = a.CameraMask,
            EntryIndex = a.EntryIndex,
            TriggerItemId = a.TriggerItemId,
            Doors = joinedTrigger.Doors
                .Select(d => new RoomTriggerDoorRef
                {
                    Target = RoomIds.GetCode(d.Door.TargetRoomId),
                    TargetRoomId = d.Door.TargetRoomId,
                    TargetEntry = d.Door.TargetEntry,
                    Opcode = d.Door.Opcode.ToString(),
                    Offset = $"0x{d.Door.Offset:x4}",
                    Model = d.Door.DoorModelId,
                    Dir = d.Door.DoorDirection,
                    Camera = d.Door.CameraCut,
                    TargetEntryResolved = d.IsTargetEntryResolved,
                    TargetEntryDemoOnly = d.IsTargetEntryDemoOnly,
                    TargetEntryOutOfRange = d.IsTargetEntryOutOfRange,
                })
                .ToList(),
            Keys = a.KeyChecks.Select(x => (int)x).ToList(),
            ItemsChecked = a.ItemChecks.Select(x => (int)x).ToList(),
            ItemsGiven = a.ItemGives
                .Select(g => new RoomTriggerItemRef
                {
                    Item = g.ItemId,
                    Count = g.Count,
                    Opcode = g.Opcode.ToString(),
                    Offset = $"0x{g.InstructionOffset:x4}",
                })
                .ToList(),
            ItemsRemoved = a.ItemRemoves
                .Select(r => new RoomTriggerItemRef
                {
                    Item = r.ItemId,
                    Count = r.Count,
                    Opcode = r.Opcode.ToString(),
                    Offset = $"0x{r.InstructionOffset:x4}",
                })
                .ToList(),
            FlagsRead = a.FlagsRead.Select(x => (int)x).ToList(),
            FlagsSet = a.FlagsSet.Select(x => (int)x).ToList(),
            Character = EventScriptCharacterRequirements.GetName(a.CharacterRequirement),
            SavePointId = a.SavePointId,
        };
    }

    private static void CollectTriggerNotes(RoomTriggerJoinResult joined, List<string> notes)
    {
        foreach (var t in joined.OutOfRangeZoneTriggers)
        {
            var a = t.Analysis;
            if (a.IsDisabled)
                continue;
            var suffix = a.ZoneLayer.HasValue ? EventCollisionLayers.GetSuffix(a.ZoneLayer.Value).ToString() : "?";
            notes.Add($"out-of-range zone trigger T{a.TriggerIndex:D2} (cond={a.ConditionType}) -> {suffix}[{a.ZoneIndex}]");
        }

        foreach (var t in joined.Triggers)
        {
            var a = t.Analysis;
            if (!a.IsWildcardZone)
                continue;
            var itemPart = a.TriggerItemId.HasValue ? $", item={a.TriggerItemId.Value}" : "";
            notes.Add($"wildcard zone trigger T{a.TriggerIndex:D2} (cond={a.ConditionType}{itemPart})");
        }

        foreach (var u in joined.UnreachableDoors)
        {
            notes.Add($"unreachable door opcode {u.Opcode} at 0x{u.Offset:x4} -> {RoomIds.GetCode(u.TargetRoomId)}:{u.TargetEntry}");
        }
    }

    private List<RoomDoorData> BuildDoors(
        string scriptStem,
        RoomTriggerJoinResult joined,
        MapRoom[] mapRoomsForBase,
        List<string> notes,
        List<string> errors)
    {
        var doorTableRoom = _doorTable.GetRoom(scriptStem)
            ?? throw new InvalidDataException($"Room '{scriptStem}' is missing from DoorTable (map.draft.json).");

        var triggerByIndex = joined.Triggers.ToDictionary(t => t.Analysis.TriggerIndex);
        var joinedByTarget = joined.Doors
            .GroupBy(d => d.Door.Target)
            .ToDictionary(g => g.Key, g => g.ToArray());

        var result = new List<RoomDoorData>(doorTableRoom.Doors.Length);
        var matchedTargets = new HashSet<EventScriptDoorTarget>();

        foreach (var tableDoor in doorTableRoom.Doors.OrderBy(d => d.Id))
        {
            var target = new EventScriptDoorTarget((ushort)tableDoor.TargetRoomId, (byte)tableDoor.TargetEntry);
            matchedTargets.Add(target);

            if (!joinedByTarget.TryGetValue(target, out var group) || group.Length == 0)
            {
                errors.Add($"{scriptStem}: DoorTable door {tableDoor.Id} -> {tableDoor.TargetRoom}:{tableDoor.TargetEntry} was not reached by any script trigger.");
                continue;
            }

            var offsets = group
                .Select(d => d.Door.Offset)
                .Distinct()
                .OrderBy(o => o)
                .ToArray();

            if (!offsets.SequenceEqual(tableDoor.Offsets.OrderBy(o => o)))
            {
                errors.Add($"{scriptStem}: door {tableDoor.Id} offsets [{string.Join(", ", offsets.Select(o => $"0x{o:x4}"))}] do not match DoorTable.");
            }

            var bindings = new List<RoomDoorBinding>();
            var keys = new SortedSet<int>();
            var itemsChecked = new SortedSet<int>();
            var flagsRead = new SortedSet<int>();
            var flagsSet = new SortedSet<int>();
            var chars = new HashSet<string>(StringComparer.Ordinal);

            foreach (var triggerIdx in group.Select(d => d.TriggerIndex).Distinct().OrderBy(i => i))
            {
                var trig = triggerByIndex[triggerIdx];
                var a = trig.Analysis;
                bindings.Add(new RoomDoorBinding
                {
                    Trigger = a.TriggerIndex,
                    Cond = a.ConditionType,
                    CondName = EventScriptConditionType.GetName(a.ConditionType),
                    Kind = EventScriptTriggerKinds.GetName(a.Kind),
                    ZoneLayer = a.ZoneLayer.HasValue ? EventCollisionLayers.GetSuffix(a.ZoneLayer.Value).ToString() : null,
                    Zone = a.ZoneIndex,
                    EntryIndex = a.EntryIndex,
                });

                foreach (var k in a.KeyChecks)
                    keys.Add(k);
                foreach (var it in a.ItemChecks)
                    itemsChecked.Add(it);
                foreach (var f in a.FlagsRead)
                    flagsRead.Add(f);
                foreach (var f in a.FlagsSet)
                    flagsSet.Add(f);
                chars.Add(EventScriptCharacterRequirements.GetName(a.CharacterRequirement));
            }

            var character = ResolveCombinedCharacter(chars);
            var first = group[0];
            var mapNodes = mapRoomsForBase
                .SelectMany(mr => mr.Doors
                    .Where(md => md.Id == tableDoor.Id)
                    .Select(md => new RoomDoorMapRef
                    {
                        Node = mr.Key,
                        Target = md.Target,
                        Kind = md.Kind,
                        Requires = [.. md.Requires],
                    }))
                .ToList();

            if (first.TargetEntry != null && first.IsTargetEntryDemoOnly)
                notes.Add($"door {tableDoor.Id} targets demo-only entry {tableDoor.TargetRoom}:{tableDoor.TargetEntry}");

            result.Add(new RoomDoorData
            {
                DoorId = tableDoor.Id,
                Target = tableDoor.TargetRoom,
                TargetRoomId = tableDoor.TargetRoomId,
                TargetEntry = tableDoor.TargetEntry,
                Opcode = tableDoor.Opcode,
                Model = tableDoor.DoorModel,
                Dir = tableDoor.DoorDirection,
                Camera = tableDoor.Camera,
                Offsets = offsets.Select(o => $"0x{o:x4}").ToList(),
                Bindings = bindings,
                Keys = [.. keys],
                ItemsChecked = [.. itemsChecked],
                FlagsRead = [.. flagsRead],
                FlagsSet = [.. flagsSet],
                Character = character,
                TargetEntryResolved = group.All(d => d.IsTargetEntryResolved),
                TargetEntryDemoOnly = group.Any(d => d.IsTargetEntryDemoOnly),
                TargetEntryOutOfRange = group.Any(d => d.IsTargetEntryOutOfRange),
                MapNodes = mapNodes,
            });
        }

        foreach (var extra in joinedByTarget.Keys)
        {
            if (!matchedTargets.Contains(extra))
            {
                errors.Add($"{scriptStem}: script door target {RoomIds.GetCode(extra.RoomId)}:{extra.Entry} is missing from DoorTable.");
            }
        }

        return result;
    }

    private (List<RoomPickupData> Pickups, List<RoomEnemyData> Enemies) BuildArrangeData(
        string scriptStem,
        int baseRoomId,
        ArrangeFile loctbl,
        WalkGrid standGrid,
        WalkGrid walkGrid,
        MapRoom[] mapRoomsForBase,
        List<string> notes)
    {
        var entries = loctbl.GetEntries(baseRoomId);
        var pickups = new List<RoomPickupData>();
        var enemies = new List<RoomEnemyData>();

        var mapItemsById = new Dictionary<int, (string NodeKey, MapItemLocation Location)>();
        foreach (var mr in mapRoomsForBase)
        {
            foreach (var loc in mr.Items)
            {
                if (loc.Id < 100)
                    mapItemsById[loc.Id] = (mr.Key, loc);
            }
        }

        for (var i = 0; i < entries.Count; i++)
        {
            var entry = entries[i];
            if (entry.IsItem)
            {
                var placeholder = MathF.Abs(entry.Position.Y) > PlaceholderHeight;
                if (placeholder)
                {
                    notes.Add($"placeholder pickup {i} (item {entry.ItemId}, y={RoomDataJson.RoundCoord(entry.Position.Y)})");
                }

                var snap = !placeholder
                    ? SnapToStandCell(standGrid, walkGrid, entry.Position)
                    : default;
                var onFloor = !placeholder &&
                    snap.HasWalkableFloor &&
                    snap.SnapDistance is float d &&
                    d <= PickupFloorReach;

                mapItemsById.TryGetValue(i, out var mapEntry);

                pickups.Add(new RoomPickupData
                {
                    Id = i,
                    Item = entry.ItemId,
                    ItemName = _map.GetItem(entry.ItemId)?.Name,
                    Amount = entry.Amount,
                    Pos = RoomDataJson.ToCoordArray(entry.Position),
                    RawPos = RoomDataJson.ToCoordArray(entry.Position),
                    Rot = RoomDataJson.ToAngleArray(entry.Rotation),
                    SpawnFlag = entry.Flag,
                    ScriptLinked = entry.IsScriptLinkedItem,
                    Placeholder = placeholder,
                    MapLocation = $"{scriptStem}/{i}",
                    MapNode = mapEntry.Location != null ? mapEntry.NodeKey : null,
                    Fixed = mapEntry.Location?.Fixed ?? false,
                    Optional = mapEntry.Location?.Optional ?? false,
                    OnFloor = onFloor,
                    FloorLevel = snap.FloorLevel,
                    SnappedCell = snap.SnappedCell,
                    SnappedPos = snap.SnappedPos?.Select(RoomDataJson.RoundCoord).ToArray(),
                    SnapDistance = snap.SnapDistance is float dist ? RoomDataJson.RoundCoord(dist) : null,
                });
            }
            else if (entry.IsEnemy)
            {
                enemies.Add(new RoomEnemyData
                {
                    Id = i,
                    Type = entry.EntityType,
                    TypeName = EnemyTypes.GetName(entry.EntityType),
                    Pos = RoomDataJson.ToCoordArray(entry.Position),
                    RawPos = RoomDataJson.ToCoordArray(entry.Position),
                    EnemyFlag = entry.EnemyFlag,
                    ActFlag = entry.ActFlag,
                    DisplayFlag = entry.DisplayFlag,
                    State = entry.EnemyState,
                    Param = entry.EnemyParam,
                });
            }
        }

        return (pickups, enemies);
    }

    private List<RoomScriptPickupData> BuildScriptPickups(
        string scriptStem,
        RoomTriggerJoinResult joined,
        MapRoom[] mapRoomsForBase)
    {
        var mapScriptLocations = new Dictionary<int, (string NodeKey, MapItemLocation Location)>();
        foreach (var mr in mapRoomsForBase)
        {
            foreach (var loc in mr.Items)
            {
                if (loc.Id >= 100)
                    mapScriptLocations[loc.Id] = (mr.Key, loc);
            }
        }

        var result = new List<RoomScriptPickupData>();
        foreach (var trig in joined.ScriptPickups)
        {
            var a = trig.Analysis;
            var mapId = 100 + a.TriggerIndex;
            var inMap = mapScriptLocations.TryGetValue(mapId, out var mapEntry);

            foreach (var give in a.ItemGives)
            {
                result.Add(new RoomScriptPickupData
                {
                    Trigger = a.TriggerIndex,
                    MapLocationId = mapId,
                    MapLocation = inMap ? $"{mapEntry.NodeKey}/{mapId}" : $"{scriptStem}/{mapId}",
                    ZoneLayer = a.ZoneLayer.HasValue ? EventCollisionLayers.GetSuffix(a.ZoneLayer.Value).ToString() : null,
                    Zone = a.ZoneIndex,
                    Item = give.ItemId,
                    ItemName = _map.GetItem(give.ItemId)?.Name,
                    Count = give.Count,
                    Opcode = give.Opcode.ToString(),
                    Offset = $"0x{give.InstructionOffset:x4}",
                    InMap = inMap && mapEntry.Location.Item == give.ItemId,
                });
            }
        }
        return result;
    }

    /// <summary>
    /// The stand cell for a point the player takes or uses from the floor: the nearest cell a walk from
    /// a door entry reaches, or, when none is within <see cref="StandCellReach"/>, the nearest cell of
    /// the whole grid (the room data then shows where the item lies, and the bot says no walk gets there).
    /// </summary>
    private static WalkGridSnapResult SnapToStandCell(WalkGrid standGrid, WalkGrid walkGrid, Vector3 pos)
    {
        var snap = WalkGridSnap.SnapPoint(standGrid, pos, preferFloorAtOrBelow: true);
        return snap.HasWalkableFloor && snap.SnapDistance <= StandCellReach
            ? snap
            : WalkGridSnap.SnapPoint(walkGrid, pos, preferFloorAtOrBelow: true);
    }

    private static RoomSaveData? BuildSaveData(RoomTriggerJoinResult joined, WalkGrid standGrid, WalkGrid walkGrid)
    {
        if (joined.SavePoints.Count == 0)
            return null;

        var saveTrig = joined.SavePoints[0];
        var a = saveTrig.Analysis;
        var pos = saveTrig.Zone != null && !saveTrig.Zone.IsEmpty ? saveTrig.Zone.Center : (Vector3?)null;
        var snap = pos.HasValue
            ? SnapToStandCell(standGrid, walkGrid, pos.Value)
            : default;

        return new RoomSaveData
        {
            Id = a.SavePointId ?? 0,
            Trigger = a.TriggerIndex,
            ZoneLayer = a.ZoneLayer.HasValue ? EventCollisionLayers.GetSuffix(a.ZoneLayer.Value).ToString() : null,
            Zone = a.ZoneIndex,
            Pos = pos.HasValue ? RoomDataJson.ToCoordArray(pos.Value) : null,
            FloorLevel = snap.FloorLevel,
            SnappedCell = snap.SnappedCell,
            SnappedPos = snap.SnappedPos?.Select(RoomDataJson.RoundCoord).ToArray(),
            SnapDistance = snap.SnapDistance is float d ? RoomDataJson.RoundCoord(d) : null,
        };
    }

    private static RoomDataIndex BuildIndex(IReadOnlyList<RoomDataDocument> rooms)
    {
        var entries = new List<RoomIndexEntry>(rooms.Count);
        foreach (var r in rooms)
        {
            entries.Add(new RoomIndexEntry
            {
                Id = r.Id,
                RoomId = r.RoomId,
                File = $"{r.Id}.json",
                Name = r.Name,
                IsVariant = r.Base != null,
                Base = r.Base,
                VariantFlag = r.VariantFlag,
                FloorLevels = r.Floor.Levels.Count,
                WalkableCells = r.Floor.Levels.Sum(l => l.WalkableCount),
                Entries = r.Entries.Count,
                UsableEntries = r.Entries.Count(e => !e.DemoOnly),
                Cameras = r.Cameras.Count,
                Zones = r.Zones.Count,
                Doors = r.Doors.Count,
                Pickups = r.Pickups.Count,
                Enemies = r.Enemies.Count,
                HasSave = r.Save != null,
                HasItemBox = r.ItemBox != null,
                NotesCount = r.Notes.Count,
            });
        }

        return new RoomDataIndex
        {
            Format = FormatVersion,
            RoomCount = rooms.Count,
            CanonicalCount = rooms.Count(r => r.Base == null),
            VariantCount = rooms.Count(r => r.Base != null),
            CellSize = RoomDataJson.RoundCoord(MtRoomCollision.DefaultCellSize),
            PlayerRadius = RoomDataJson.RoundCoord(MtRoomCollision.DefaultPlayerRadius),
            Rooms = entries,
        };
    }

    private static string ResolveCombinedCharacter(HashSet<string> chars)
    {
        if (chars.Count == 0)
            return "any";
        if (chars.Count == 1)
            return chars.First();

        var specific = chars.Where(c => c != "any").ToArray();
        if (specific.Length == 1)
            return specific[0];

        return "conditional";
    }

    private static string GetWallMaskName(uint mask) => mask switch
    {
        MtRoomCollision.PrimaryWallMask => "primary",
        MtRoomCollision.StairMask => "stairs",
        MtRoomCollision.EnemyWallMask => "enemy",
        MtRoomCollision.SpiderWallMask => "spider",
        MtRoomCollision.SpiderUpperWallMask => "spiderUpper",
        MtRoomCollision.LedgeMask => "ledge",
        MtRoomCollision.PushBoxMask => "pushBox",
        MtRoomCollision.SpecialEnemyWallMask => "specialEnemy",
        MtRoomCollision.WideStairMask => "wideStair",
        _ => $"0x{mask:x}",
    };

    private static ArrangeFile LoadLoctbl(string gamePath)
    {
        var arcPath = ModBuilder.GetNativePath(gamePath, LocTbl.ArcPath);
        if (!File.Exists(arcPath))
            throw new FileNotFoundException($"Missing {LocTbl.ArcPath}.", arcPath);

        var arc = new ArcFile(File.ReadAllBytes(arcPath));
        return new ArrangeFile(arc.GetFileData(LocTbl.WithExtension(LocTbl.Normal)));
    }

    private static bool IsGameplaySceneCode(string code) =>
        code.Length == 4 && GameplayPrefixes.Contains(code[..2], StringComparer.Ordinal);
}
