using IntelOrca.Biohazard.BioRand.RE0.Doors;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using GroupItem = IntelOrca.Biohazard.BioRand.RandomizerConfigurationDefinition.GroupItem;
using GroupItemCategory = IntelOrca.Biohazard.BioRand.RandomizerConfigurationDefinition.GroupItemCategory;

namespace IntelOrca.Biohazard.BioRand.RE0;

/// <summary>
/// Builds the user-facing configuration options. Item options are generated from
/// the item definitions in the map, as in BioRand classic. Enemy options come from
/// <see cref="EnemyTypes"/>.
/// </summary>
public static class Re0ConfigurationDefinition
{
    public const int DefaultStackMax = 15;

    public static RandomizerConfigurationDefinition Create(Map map)
    {
        var result = new RandomizerConfigurationDefinition();
        result.CreatePage("General");
        AddItemOptions(result, map);
        AddEnemyOptions(result);
        AddDoorOptions(result);
        return result;
    }

    private static void AddDoorOptions(RandomizerConfigurationDefinition result)
    {
        var page = result.CreatePage("Doors");
        var group = page.CreateGroup("General");
        group.Warning = "Experimental, not yet tested in game. The facility and the treatment plant are rebuilt from groups of rooms: the train, the cable car split, story, boss, lift and elevator rooms keep their own doors. Doors that lead nowhere in a seed are sealed (\"It is locked.\").";
        group.Items.Add(new GroupItem()
        {
            Id = DoorRandomizerOptions.RandomizeKey,
            Label = "Randomize doors (experimental)",
            Description = "Build a new map from groups of rooms: each part of the story starts and ends where it does in the game, and the rooms in between are joined in a new order. Keys are placed for the new map, and a typewriter can always be reached from the start of each part.",
            Type = "switch",
            Default = false
        });
        group.Items.Add(new GroupItem()
        {
            Id = DoorRandomizerOptions.ModeKey,
            Label = "Mode",
            Description = "Coop uses all rooms. Solo only reconnects rooms where Rebecca alone is needed: rooms with Billy-only or two-character actions, and split rooms, keep their vanilla doors.",
            Type = "dropdown",
            Options = DoorRandomizerOptions.ModeOptions,
            Default = "coop"
        });
        group.Items.Add(new GroupItem()
        {
            Id = DoorRandomizerOptions.RoomsKey,
            Label = "Rooms",
            Description = "How many of the rooms that can be left out are in the map: 0 only uses the rooms each part of the story needs, 1 uses as many rooms as fit. Rooms left out can not be reached and hold nothing that is needed.",
            Type = "range",
            Min = 0,
            Max = 1,
            Step = 0.01,
            Default = 1.0
        });
    }

    private static void AddItemOptions(RandomizerConfigurationDefinition result, Map map)
    {
        var items = map.Items
            .OrderBy(x => x.Key)
            .Select(x => x.Value)
            .DistinctBy(x => x.Kind)
            .ToArray();
        var weapons = items.Where(x => x.IsWeapon).ToArray();
        var stackable = items.Where(x => x.IsAmmo || x.IsInk).ToArray();
        var distributed = items.Where(x => x.IsAmmo || x.IsHealth || x.IsInk).ToArray();
        if (weapons.Length == 0 && distributed.Length == 0)
            return;

        var page = result.CreatePage("Items");
        if (weapons.Length != 0)
        {
            var group = page.CreateGroup("Weapons");
            group.Warning = "At most one weapon of each kind is placed.";
            foreach (var item in weapons)
            {
                group.Items.Add(new GroupItem()
                {
                    Id = $"items/weapon/enabled/{item.Kind}",
                    Label = item.Name,
                    Description = $"Place the {item.Name} somewhere in the game.",
                    Type = "switch",
                    Default = true
                });
            }

            group = page.CreateGroup("Weapons (Initial Ammo)");
            foreach (var item in weapons.Where(x => x.Max > 1))
            {
                group.Items.Add(new GroupItem()
                {
                    Id = $"items/weapon/initial/min/{item.Kind}",
                    Label = $"Min. {item.Name}",
                    Type = "range",
                    Min = 0,
                    Max = item.Max,
                    Step = 1,
                    Default = 0
                });
                group.Items.Add(new GroupItem()
                {
                    Id = $"items/weapon/initial/max/{item.Kind}",
                    Label = $"Max. {item.Name}",
                    Type = "range",
                    Min = 0,
                    Max = item.Max,
                    Step = 1,
                    Default = item.Max
                });
            }
        }

        if (stackable.Length != 0)
        {
            var group = page.CreateGroup("Stack");
            foreach (var item in stackable)
            {
                group.Items.Add(new GroupItem()
                {
                    Id = $"items/stack/min/{item.Kind}",
                    Label = $"Min. {item.Name}",
                    Type = "range",
                    Min = 1,
                    Max = item.Max,
                    Step = 1,
                    Default = 1
                });
                group.Items.Add(new GroupItem()
                {
                    Id = $"items/stack/max/{item.Kind}",
                    Label = $"Max. {item.Name}",
                    Type = "range",
                    Min = 1,
                    Max = item.Max,
                    Step = 1,
                    Default = Math.Min(DefaultStackMax, item.Max)
                });
            }
        }

        if (distributed.Length != 0)
        {
            var group = page.CreateGroup("Item Distribution");
            group.Warning = "Relative amounts of each item placed in locations without a key or weapon.";
            foreach (var item in distributed)
            {
                group.Items.Add(new GroupItem()
                {
                    Id = $"items/distribution/{item.Kind}",
                    Label = item.Name,
                    Type = "range",
                    Min = 0,
                    Max = 1,
                    Step = 0.01,
                    Default = item.IsInk ? 0.2 : 0.5,
                    Category = GetCategory(item.Kind)
                });
            }
        }
    }

    private static void AddEnemyOptions(RandomizerConfigurationDefinition result)
    {
        var page = result.CreatePage("Enemies");
        var group = page.CreateGroup("General");
        group.Warning = "Enemies keep their vanilla positions and numbers. Bosses and scripted enemies are never changed.";
        group.Items.Add(new GroupItem()
        {
            Id = EnemyRandomizerOptions.RoomsKey,
            Label = "Rooms",
            Description = "Fraction of the rooms with enemies whose enemies are randomized. Save rooms are left alone.",
            Type = "range",
            Min = 0,
            Max = 1,
            Step = 0.01,
            Default = 1.0
        });
        group.Items.Add(new GroupItem()
        {
            Id = EnemyRandomizerOptions.DifficultyKey,
            Label = "Zombie HP",
            Description = "Vanilla keeps each zombie's HP tier. Easy, Medium and Hard pick weaker, any or stronger tiers for randomized zombies.",
            Type = "dropdown",
            Options = EnemyRandomizerOptions.DifficultyOptions,
            Default = nameof(EnemyDifficulty.Vanilla)
        });

        group = page.CreateGroup("Enemy Distribution");
        group.Warning = "Relative number of randomized rooms given each kind of enemy. A room given zombies swaps between zombie models. Rooms only get enemies that fit them.";
        foreach (var family in EnemyTypes.PlaceableFamilies)
        {
            // No Lurker slider: every water room keeps its vanilla Lurker, so the randomizer never places one (#80).
            if (family == EnemyTypes.Lurker)
                continue;
            group.Items.Add(new GroupItem()
            {
                Id = EnemyRandomizerOptions.DistributionKeyPrefix + family.Key,
                Label = family.Name,
                Description = family == EnemyTypes.Zombie
                    ? "Relative number of randomized rooms given zombies. Zombies swap between zombie models."
                    : $"Relative number of randomized rooms given {family.Name} enemies.",
                Type = "range",
                Min = 0,
                Max = 1,
                Step = 0.01,
                Default = family.DefaultWeight
            });
        }
    }

    private static GroupItemCategory GetCategory(string kind)
    {
        return kind.Split('/')[0] switch
        {
            "ammo" => new GroupItemCategory() { BackgroundColor = "#66f", TextColor = "#fff", Label = "Ammo" },
            "health" => new GroupItemCategory() { BackgroundColor = "#696", TextColor = "#fff", Label = "Health" },
            "ink" => new GroupItemCategory() { BackgroundColor = "#000", TextColor = "#fff", Label = "Ink" },
            _ => new GroupItemCategory() { BackgroundColor = "#333", TextColor = "#fff", Label = "None" },
        };
    }
}
