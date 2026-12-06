using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using GroupItem = IntelOrca.Biohazard.BioRand.RandomizerConfigurationDefinition.GroupItem;
using GroupItemCategory = IntelOrca.Biohazard.BioRand.RandomizerConfigurationDefinition.GroupItemCategory;

namespace IntelOrca.Biohazard.BioRand.RE0;

/// <summary>
/// Builds the user-facing configuration options. Item options are generated from
/// the item definitions in the map, as in BioRand classic.
/// </summary>
public static class Re0ConfigurationDefinition
{
    public const int DefaultStackMax = 15;

    public static RandomizerConfigurationDefinition Create(Map map)
    {
        var result = new RandomizerConfigurationDefinition();
        result.CreatePage("General");

        var items = map.Items
            .OrderBy(x => x.Key)
            .Select(x => x.Value)
            .DistinctBy(x => x.Kind)
            .ToArray();
        var weapons = items.Where(x => x.IsWeapon).ToArray();
        var stackable = items.Where(x => x.IsAmmo || x.IsInk).ToArray();
        var distributed = items.Where(x => x.IsAmmo || x.IsHealth || x.IsInk).ToArray();
        if (weapons.Length == 0 && distributed.Length == 0)
            return result;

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
        return result;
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
