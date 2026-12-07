using System.Collections.Immutable;
using IntelOrca.Biohazard.BioRand.Extensions;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

/// <summary>
/// Fills every location that has no key item: fixed locations keep their vanilla item,
/// then one of each enabled weapon group,
/// then ammo, health and ink ribbons by the configured distribution. Ported from
/// BioRand classic.
/// </summary>
/// <remarks>
/// Config keys:
/// <c>items/weapon/enabled/{kind}</c>, <c>items/weapon/initial/min|max/{kind}</c>,
/// <c>items/distribution/{kind}</c>, <c>items/stack/min|max/{kind}</c>.
/// </remarks>
public sealed class ItemRandomizer
{
    public ImmutableArray<ItemPlacement> Randomize(
        Map map,
        RandomizerConfiguration config,
        Rng rng,
        IEnumerable<ItemPlacement> assigned)
    {
        var result = new List<ItemPlacement>();
        var assignedLocations = assigned.Select(x => x.Location).ToHashSet();

        // Fixed locations keep their vanilla item
        foreach (var (room, location) in map.AllItemLocations)
        {
            if (!location.Fixed || assignedLocations.Contains(location.GetLocationId(room)))
                continue;
            var itemId = location.Item ?? 0;
            result.Add(Create(room, location, itemId, location.Count ?? 1, map.GetItem(itemId)?.IsKey == true));
            assignedLocations.Add(location.GetLocationId(room));
        }

        var slots = new ItemSlotCollection(map, assignedLocations, rng);

        // Weapons the characters join with
        var inventoryWeapons = map.Characters.Values
            .SelectMany(x => x.Inventory)
            .Select(x => (x.Item, Definition: map.GetItem(x.Item)!))
            .Where(x => x.Definition.IsWeapon)
            .Select(x => new WeaponInfo(x.Item, x.Definition, config))
            .ToArray();

        // Weapons: at most one per group (e.g. one handgun)
        var weapons = map.Items
            .Where(x => x.Value.IsWeapon)
            .OrderBy(x => x.Key)
            .Select(x => new WeaponInfo(x.Key, x.Value, config))
            .Shuffle(rng);
        var weaponGroups = new HashSet<string>(inventoryWeapons.Select(x => x.Group));
        var weaponsPlaced = new List<WeaponInfo>(inventoryWeapons);
        foreach (var weapon in weapons)
        {
            if (!weapon.Enabled)
                continue;
            if (!weaponGroups.Add(weapon.Group))
                continue;
            if (slots.DequeueNormalFirst() is not (MapRoom room, MapItemLocation location))
                break;

            var amount = rng.Next(weapon.MinInitial, Math.Max(weapon.MinInitial, weapon.MaxInitial) + 1);
            result.Add(Create(room, location, weapon.Type, amount));
            weaponsPlaced.Add(weapon);
        }

        // Everything else
        var weights = map.Items
            .Where(x => !x.Value.IsKey && !x.Value.IsWeapon)
            .OrderBy(x => x.Key)
            .Select(x => (Type: x.Key, Definition: x.Value, Weight: config.GetValueOrDefault($"items/distribution/{x.Value.Kind}", 0.0)))
            .Where(x => x.Weight > 0)
            // Ammo is only useful if a weapon that fires it is placed or in a starting inventory
            .Where(x => !x.Definition.IsAmmo || weaponsPlaced.Any(w => w.Definition.SupportsAmmo(x.Type)))
            .ToArray();

        var totalWeight = weights.Sum(x => x.Weight);
        var totalSlots = slots.Count;
        if (totalWeight > 0)
        {
            var itemCounts = weights
                .Select(x => (x.Type, x.Definition, Count: (int)Math.Ceiling(x.Weight / totalWeight * totalSlots)))
                .OrderBy(x => x.Count)
                .ThenBy(x => x.Type)
                .ToArray();

            foreach (var (type, definition, count) in itemCounts)
            {
                var minStack = Math.Clamp(config.GetValueOrDefault($"items/stack/min/{definition.Kind}", 1), 1, Math.Max(1, definition.Max));
                var maxStack = Math.Min(definition.Max, config.GetValueOrDefault($"items/stack/max/{definition.Kind}", definition.Max));
                for (var i = 0; i < count; i++)
                {
                    if (slots.DequeueAny() is not (MapRoom room, MapItemLocation location))
                        break;

                    var amount = rng.Next(minStack, Math.Max(minStack, maxStack) + 1);
                    result.Add(Create(room, location, type, amount));
                }
            }
        }

        // Anything left over is empty
        while (slots.DequeueAny() is (MapRoom room, MapItemLocation location))
            result.Add(Create(room, location, 0, 0));

        return [.. result.OrderBy(x => x.Location, StringComparer.Ordinal)];
    }

    private static ItemPlacement Create(MapRoom room, MapItemLocation location, int itemId, int count, bool isKey = false) =>
        new(location.GetLocationId(room), room.Key, location.Id, itemId, count, isKey);

    private sealed class ItemSlotCollection
    {
        private readonly Rng _rng;
        private readonly Queue<(MapRoom, MapItemLocation)> _normalPriority = [];
        private readonly Queue<(MapRoom, MapItemLocation)> _lowPriority = [];

        public int Count => _normalPriority.Count + _lowPriority.Count;

        public ItemSlotCollection(Map map, HashSet<string> assigned, Rng rng)
        {
            _rng = rng;
            var all = map.AllItemLocations
                .Where(x => !assigned.Contains(x.Location.GetLocationId(x.Room)))
                .OrderBy(x => x.Location.GetLocationId(x.Room), StringComparer.Ordinal)
                .Shuffle(rng);
            foreach (var slot in all)
            {
                if (slot.Location.Optional)
                    _lowPriority.Enqueue(slot);
                else
                    _normalPriority.Enqueue(slot);
            }
        }

        public (MapRoom, MapItemLocation)? DequeueNormalFirst()
        {
            if (_normalPriority.Count != 0)
                return _normalPriority.Dequeue();
            if (_lowPriority.Count != 0)
                return _lowPriority.Dequeue();
            return null;
        }

        public (MapRoom, MapItemLocation)? DequeueAny()
        {
            var count = Count;
            if (count == 0)
                return null;

            var index = _rng.Next(0, count);
            return index >= _normalPriority.Count
                ? _lowPriority.Dequeue()
                : _normalPriority.Dequeue();
        }
    }

    private sealed class WeaponInfo(int type, MapItemDefinition definition, RandomizerConfiguration config)
    {
        public int Type => type;
        public MapItemDefinition Definition => definition;
        public string Group { get; } = definition.Kind.Split('/').ElementAtOrDefault(1) ?? definition.Kind;
        public bool Enabled { get; } = config.GetValueOrDefault($"items/weapon/enabled/{definition.Kind}", false);
        public int MinInitial { get; } = Math.Clamp(config.GetValueOrDefault($"items/weapon/initial/min/{definition.Kind}", 0), 0, Math.Max(0, definition.Max));
        public int MaxInitial { get; } = config.GetValueOrDefault($"items/weapon/initial/max/{definition.Kind}", 0);
    }
}
