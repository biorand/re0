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

    /// <param name="map">The game map.</param>
    public static RandomizerConfigurationDefinition Create(Map map)
    {
        var result = new RandomizerConfigurationDefinition();
        var general = result.CreatePage("General");
        AddItemBoxOptions(general);
        AddDoorOptions(general);
        AddItemOptions(result, map);
        AddEnemyOptions(result);
        AddHealthOptions(result);
        return result;
    }

    private static void AddItemBoxOptions(RandomizerConfigurationDefinition.Page page)
    {
        var group = page.CreateGroup("Item Box");
        group.Items.Add(new GroupItem()
        {
            Id = ItemBoxOptions.ModeKey,
            Label = "Item box",
            Description = "None keeps the vanilla game. Typewriter opens a shared item box from any typewriter. Box places the item box from Resident Evil HD Remaster in every typewriter room.",
            Type = "dropdown",
            Options = ItemBoxOptions.ModeOptions,
            Default = nameof(ItemBoxMode.None)
        });
        group.Items.Add(new GroupItem()
        {
            Id = ItemBoxOptions.ListKey,
            Label = "RE1 list view",
            Description = "Show the box as the scrolling list from Resident Evil HD Remaster. Off opens the box in the game's own partner bag window, six slots at a time. Only with an item box.",
            Type = "switch",
            Default = true
        });
        group.Items.Add(new GroupItem()
        {
            Id = ItemBoxOptions.AllowLeaveKey,
            Label = "Allow leaving items",
            Description = "Keep the inventory's Leave option, which drops an item on the floor, while there is an item box. Off by default, as in re0box.",
            Type = "switch",
            Default = false
        });
    }

    private static void AddDoorOptions(RandomizerConfigurationDefinition.Page page)
    {
        var group = page.CreateGroup("Doors");
        group.Items.Add(new GroupItem()
        {
            Id = DoorRandomizerOptions.RandomizeKey,
            Label = "Randomize doors",
            Description = "Build a new map from a start room to the final arena, connecting rooms through random doors. The seed starts in a random room with Rebecca and Billy together. Doors that lead nowhere are locked. Keys are placed for the new map, so this needs Randomize keys.",
            Type = "switch",
            Default = false
        });
        group.Items.Add(new GroupItem()
        {
            Id = DoorRandomizerOptions.RoomsKey,
            Label = "Rooms (%)",
            Description = "How many rooms are in the map, as a percentage of the rooms available. 0% is the smallest map: the start, the end and four hub rooms. 100% uses as many rooms as the doors can connect.",
            Type = "range",
            Min = 0,
            Max = 100,
            Step = 1,
            Default = 100.0
        });
        group.Items.Add(new GroupItem()
        {
            Id = DoorRandomizerOptions.ModeKey,
            Label = "Mode",
            Description = "Coop: Rebecca and Billy start together. Solo: Rebecca plays alone and the map only uses rooms she can clear without Billy; he joins for the finale, when she enters the last rooms. Only with Randomize doors on.",
            Type = "dropdown",
            Options = DoorRandomizerOptions.ModeOptions,
            Default = nameof(DoorMode.Coop)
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
        var general = page.CreateGroup("General");
        general.Items.Add(new GroupItem()
        {
            Id = ItemRandomizerOptions.RandomizeKeysKey,
            Label = "Randomize keys",
            Description = "Place the key items at new locations, on a route that keeps the seed beatable. Off keeps every key where the game puts it.",
            Type = "switch",
            Default = true
        });
        general.Items.Add(new GroupItem()
        {
            Id = ItemRandomizerOptions.RandomizeItemsKey,
            Label = "Randomize items",
            Description = "Place new weapons, ammo, health and ink ribbons. Off keeps the game's items; with Randomize keys on, the items keys took the place of move to where those keys were. Off, the Weapons, Stack and Item Distribution settings are not used.",
            Type = "switch",
            Default = true
        });
        if (weapons.Length != 0)
        {
            var group = page.CreateGroup("Weapons");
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
        group.Warning = "Enemies keep their vanilla positions and numbers unless Enemy Count is on. Bosses and scripted enemies are never changed.";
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

        AddEnemyCountOptions(page);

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

    private static void AddEnemyCountOptions(RandomizerConfigurationDefinition.Page page)
    {
        var group = page.CreateGroup("Enemy Count");
        group.Items.Add(new GroupItem()
        {
            Id = EnemyCountOptions.EnabledKey,
            Label = "Randomize enemy count",
            Description = "Change how many enemies each room has. Normal only. Added enemies are of the room's kind of enemy (or a random kind in a room that had none). " +
                "Bosses, scripted enemies, save rooms and rooms with a script that counts enemies are left alone, so some rooms keep more than Max. " +
                "Start a new game for each seed: a save from another seed can put added enemies in the wrong place.",
            Type = "switch",
            Default = false
        });
        group.Items.Add(new GroupItem()
        {
            Id = EnemyCountOptions.MinKey,
            Label = "Min. enemies per room",
            Description = "Fewest enemies a room is given. Rooms that keep fixed enemies can have more.",
            Type = "range",
            Min = 0,
            Max = EnemyCountOptions.MaxPerRoom,
            Step = 1,
            Default = EnemyCountOptions.DefaultMin
        });
        group.Items.Add(new GroupItem()
        {
            Id = EnemyCountOptions.MaxKey,
            Label = "Max. enemies per room",
            Description = "Most enemies a room is given. Rooms with little open floor get fewer.",
            Type = "range",
            Min = 0,
            Max = EnemyCountOptions.MaxPerRoom,
            Step = 1,
            Default = EnemyCountOptions.DefaultMax
        });
        group.Items.Add(new GroupItem()
        {
            Id = EnemyCountOptions.EmptyRoomsPercentKey,
            Label = "Rooms without enemies (%)",
            Description = "Percentage of the rooms without enemies in the original game that are given some.",
            Type = "range",
            Min = 0,
            Max = 100,
            Step = 1,
            Default = EnemyCountOptions.DefaultEmptyRoomsPercent
        });
    }

    private static void AddHealthOptions(RandomizerConfigurationDefinition result)
    {
        var page = result.CreatePage("Health");

        var general = page.CreateGroup("General");
        general.Warning = "HP values use Normal difficulty as the baseline (the game scales them by 0.4x on Easy and 1.2x on Hard). Leaving both off keeps the vanilla HP tables and preserves the Zombie HP tier setting on the Enemies page.";
        general.Items.Add(new GroupItem()
        {
            Id = EnemyHealthOptions.RandomizeEnemiesKey,
            Label = "Random Enemy Health",
            Description = "Patch standard enemy HP ranges from the Enemies group below. When off, vanilla enemy HP tables and Zombie HP tiers are used.",
            Type = "switch",
            Default = false
        });
        general.Items.Add(new GroupItem()
        {
            Id = EnemyHealthOptions.RandomizeBossesKey,
            Label = "Random Boss Health",
            Description = "Patch boss HP ranges from the Bosses group below. When off, vanilla boss HP tables are used.",
            Type = "switch",
            Default = false
        });

        var enemies = page.CreateGroup("Enemies");
        enemies.Warning = "Requires Random Enemy Health. Defaults match vanilla Normal HP; each seed rolls 16 HP slots per enemy in its Min-Max range.";
        AddHealthRangeControls(enemies, EnemyHealthTargets.Enemies, EnemyHealthOptions.EnemySliderMax, isBoss: false);

        var bosses = page.CreateGroup("Bosses");
        bosses.Warning = "Requires Random Boss Health. Defaults match vanilla Normal HP; each seed rolls one HP value per boss in its Min-Max range.";
        AddHealthRangeControls(bosses, EnemyHealthTargets.Bosses, EnemyHealthOptions.BossSliderMax, isBoss: true);
    }

    private static void AddHealthRangeControls(
        RandomizerConfigurationDefinition.Group group,
        System.Collections.Immutable.ImmutableArray<EnemyHealthTarget> targets,
        int sliderMax,
        bool isBoss)
    {
        foreach (var target in targets)
        {
            var vanilla = target.DefaultMinHp == target.DefaultMaxHp
                ? $"{target.DefaultMinHp}"
                : $"{target.DefaultMinHp}-{target.DefaultMaxHp}";
            var note = target.DescriptionNote is string extra ? $" ({extra})" : "";
            var kind = isBoss ? "boss" : "enemy";

            group.Items.Add(new GroupItem()
            {
                Id = target.MinConfigKey,
                Label = $"{target.Name} - Min",
                Description = $"Minimum Normal-difficulty HP for {target.Name}{note}. Vanilla: {vanilla}. Swapped automatically if above Max; requires Random {(isBoss ? "Boss" : "Enemy")} Health.",
                Type = "range",
                Min = EnemyHealthOptions.MinHp,
                Max = sliderMax,
                Step = 1,
                Default = target.DefaultMinHp
            });
            group.Items.Add(new GroupItem()
            {
                Id = target.MaxConfigKey,
                Label = $"{target.Name} - Max",
                Description = $"Maximum Normal-difficulty HP for {target.Name}{note}. Vanilla: {vanilla}. Affects {kind} HP rolls when Random {(isBoss ? "Boss" : "Enemy")} Health is on.",
                Type = "range",
                Min = EnemyHealthOptions.MinHp,
                Max = sliderMax,
                Step = 1,
                Default = target.DefaultMaxHp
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
