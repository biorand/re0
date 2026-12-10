using System.Numerics;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using IntelOrca.Biohazard.Mt.Arrange;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

public class ArrangeEditTests
{
    private static ArrangeFile CreateTable()
    {
        var builder = new ArrangeFile.Builder();
        var room = builder.GetOrAddRoom(5);
        room.Entries.Add(new ArrangeBuilderEntry { EntityType = ArrangeEntityType.ZombiePassengerSuit, Param5 = 7 });
        room.Entries.Add(ArrangeBuilderEntry.CreateItem(32, 15, new Vector3(1, 2, 3), new Vector3(0, 1, 0)));
        builder.GetOrAddRoom(7).Entries.Add(ArrangeBuilderEntry.CreateItem(43, 1, Vector3.Zero, Vector3.Zero));
        return builder.ToArrangeFile();
    }

    [Fact]
    public void ApplyAll_ChangesOnlyTheGivenFields()
    {
        var vanilla = CreateTable();
        var edited = ArrangeEdit.ApplyAll(vanilla, [
            new ArrangeEdit(5, 1) { ExpectedEntityType = ArrangeEntityType.Item, ExpectedSubType = 32, SubType = 5, Amount = 2 }
        ]);

        Assert.Equal(vanilla.Data.Length, edited.Data.Length);
        var before = vanilla.Data.ToArray();
        var after = edited.Data.ToArray();
        var changed = Enumerable.Range(0, before.Length).Where(i => before[i] != after[i]).ToArray();
        var record = vanilla.Rooms[0].Offset + ArrangeFile.RoomHeaderSize + ArrangeEntry.Size;
        Assert.Equal([record + 1, record + 6], changed);

        var item = edited.GetEntries(5)[1];
        Assert.Equal(5, item.ItemId);
        Assert.Equal(2, item.Amount);
        Assert.Equal(0xFF, item.Param5);
        Assert.Equal(new Vector3(1, 2, 3), item.Position);
    }

    [Fact]
    public void ApplyAll_RemoveKeepsRecordCount()
    {
        var edited = ArrangeEdit.ApplyAll(CreateTable(), [new ArrangeEdit(7, 0) { EntityType = 0 }]);
        var entry = Assert.Single(edited.GetEntries(7));
        Assert.Equal(0, entry.EntityType);
        Assert.Equal(43, entry.ItemId);
    }

    [Fact]
    public void ApplyAll_ChecksExpectedValues()
    {
        var table = CreateTable();
        Assert.Throws<InvalidOperationException>(() => ArrangeEdit.ApplyAll(table, [new ArrangeEdit(5, 0) { ExpectedEntityType = ArrangeEntityType.Item, SubType = 1 }]));
        Assert.Throws<InvalidOperationException>(() => ArrangeEdit.ApplyAll(table, [new ArrangeEdit(5, 1) { ExpectedSubType = 33, SubType = 1 }]));
    }

    [Fact]
    public void ApplyAll_RejectsMissingAndDuplicateRecords()
    {
        var table = CreateTable();
        Assert.Throws<InvalidOperationException>(() => ArrangeEdit.ApplyAll(table, [new ArrangeEdit(6, 0) { SubType = 1 }]));
        Assert.Throws<InvalidOperationException>(() => ArrangeEdit.ApplyAll(table, [new ArrangeEdit(5, 2) { SubType = 1 }]));
        Assert.Throws<InvalidOperationException>(() => ArrangeEdit.ApplyAll(table, [new ArrangeEdit(5, 1) { SubType = 1 }, new ArrangeEdit(5, 1) { Amount = 1 }]));
    }

    [Fact]
    public void ItemEdits_CoverEveryNonFixedLocation()
    {
        var map = Mapping.Map.LoadEmbedded();
        var generation = Re0Generator.Generate(map, TestMaps.DefaultConfig(map), 1234);
        var edits = ItemArrangeEdits.Create(map, generation.Placements);

        var expected = map.AllItemLocations.Where(x => !x.Location.Fixed).Select(x => x.Location.GetLocationId(x.Room)).Order(StringComparer.Ordinal);
        Assert.Equal(expected, edits.Select(x => x.Description!).Order(StringComparer.Ordinal));
        Assert.All(edits, edit =>
        {
            Assert.Equal(LocTbl.Normal, edit.Table);
            Assert.Equal(ArrangeEntityType.Item, edit.ExpectedEntityType);
            Assert.Null(edit.Position);
            Assert.Null(edit.Flag);
            Assert.Null(edit.Param3);
            Assert.Null(edit.Param5);
        });
    }

    [Fact]
    public void ItemEdits_EmptyLocationTakesRecordOut()
    {
        var map = Mapping.Map.LoadEmbedded();
        var (room, location) = map.AllItemLocations.First(x => !x.Location.Fixed);
        var placement = new ItemPlacement(location.GetLocationId(room), room.Key, location.Id, 0, 0, false);
        var edit = Assert.Single(ItemArrangeEdits.Create(map, [placement]));
        Assert.Equal((byte)0, edit.EntityType);
        Assert.Null(edit.SubType);
        Assert.Null(edit.Amount);
    }

    [Fact]
    public void ItemEdits_RejectsChangedFixedLocation()
    {
        var map = Mapping.Map.LoadEmbedded();
        var (room, location) = map.AllItemLocations.First(x => x.Location.Fixed);
        var other = location.Item == 43 ? 44 : 43;
        var placement = new ItemPlacement(location.GetLocationId(room), room.Key, location.Id, other, 1, false);
        Assert.Throws<InvalidOperationException>(() => ItemArrangeEdits.Create(map, [placement]));
    }

    [Fact]
    public void EnemyEdits_WriteEveryCampaignTable()
    {
        var map = Mapping.Map.LoadEmbedded();
        var enemies = Re0Generator.Generate(map, TestMaps.DefaultConfig(map), 1234).Enemies;
        Assert.NotEmpty(enemies);

        var edits = EnemyArrangeEdits.Create(enemies).ToList();

        Assert.Equal(enemies.Length * LocTbl.Campaign.Count, edits.Count);
        foreach (var table in LocTbl.Campaign)
        {
            var tableEdits = edits.Where(x => x.Table == table).ToList();
            Assert.Equal(enemies.Select(x => (x.RoomId, x.EntryIndex, x.OldType, x.NewType, x.OldState, x.NewState, x.OldParam, x.NewParam)),
                tableEdits.Select(x => (x.RoomId, x.Index, x.ExpectedEntityType!.Value, x.EntityType!.Value, x.ExpectedParam5!.Value, x.Param5!.Value, x.ExpectedAmount!.Value, x.Amount!.Value)));
        }
    }

    [Fact]
    public void EnemyEdits_ForRecordRemovedOnNormal_WriteOnlyEasyAndHard()
    {
        var map = Mapping.Map.LoadEmbedded();
        var edit = Re0Generator.Generate(map, TestMaps.DefaultConfig(map), 1234).Enemies[0];
        var removal = new EnemyRemoval(edit.Room, edit.EntryIndex, edit.OldType, edit.OldState, edit.OldParam);

        var edits = EnemyArrangeEdits.Create([edit], removedOnNormal: [removal]).ToList();

        Assert.Equal([@"arrange\loctbl0000", @"arrange\loctbl0200"], edits.Select(x => x.Table).Order());
        Assert.All(edits, x => Assert.Equal(edit.NewType, x.EntityType));
    }

    [Fact]
    public void EnemyEdits_LeaveOutExceptedRoomsInEveryTable()
    {
        var map = Mapping.Map.LoadEmbedded();
        var enemies = Re0Generator.Generate(map, TestMaps.DefaultConfig(map), 1234).Enemies;
        var room = enemies[0].Room;

        var edits = EnemyArrangeEdits.Create(enemies, except: [room.ToUpperInvariant()]).ToList();

        Assert.DoesNotContain(edits, x => x.RoomId == enemies[0].RoomId);
        Assert.Equal(enemies.Count(x => x.Room != room) * LocTbl.Campaign.Count, edits.Count);
    }
}
