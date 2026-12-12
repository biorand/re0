using System.Collections.Immutable;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;
using IntelOrca.Biohazard.BioRand.Routing;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

public sealed class KeyRandomizerResult(ImmutableArray<ItemPlacement> placements, ImmutableArray<ItemPlacement> routeOrder)
{
    public static KeyRandomizerResult Empty { get; } = new([], []);

    /// <summary>
    /// Key item placements by location.
    /// </summary>
    public ImmutableArray<ItemPlacement> Placements => placements;

    /// <summary>
    /// The same placements, in the order the route finder placed them.
    /// </summary>
    public ImmutableArray<ItemPlacement> RouteOrder => routeOrder;
}

/// <summary>
/// Places key items: map → <see cref="GraphBuilder"/> → route.
/// </summary>
public sealed class KeyRandomizer
{
    public const int DeadEndLimit = 1000;

    /// <summary>
    /// Every key at its vanilla location, for seeds with key randomization off (biorand/re0#161). There is no
    /// route order.
    /// </summary>
    public static KeyRandomizerResult Vanilla(Map map)
    {
        var placements = map.AllItemLocations
            .Where(x => x.Location.Item is int item && map.GetItem(item)?.IsKey == true)
            .Select(x => new ItemPlacement(x.Location.GetLocationId(x.Room), x.Room.Key, x.Location.Id, x.Location.Item!.Value, x.Location.Count ?? 1, IsKey: true))
            .OrderBy(x => x.Location, StringComparer.Ordinal)
            .ToImmutableArray();
        return new KeyRandomizerResult(placements, []);
    }

    public KeyRandomizerResult Randomize(Map map, Rng rng)
    {
        if (map.Rooms.Count == 0)
            return KeyRandomizerResult.Empty;

        var keyGraph = KeyGraph.Build(map);
        var seed = rng.Next(0, int.MaxValue);

        var deadEnds = 0;
        Route route;
        try
        {
            route = keyGraph.Graph.GenerateRoute(seed, new RouteFinderOptions()
            {
                DebugDeadendCallback = _ =>
                {
                    if (++deadEnds >= DeadEndLimit)
                        throw new RandomizerUserException("Failed to find a route: too many dead ends.");
                }
            });
        }
        catch (RouteFinderException ex)
        {
            throw new RandomizerUserException($"Failed to find a route: {ex.Message}");
        }

        if (!route.AllNodesVisited)
            throw new RandomizerUserException("Failed to find a route: some rooms or items can not be reached.");
        if (route.Solve() != RouteSolverResult.Ok)
            throw new RandomizerUserException("Failed to find a route: the route may soft lock.");

        var placements = new List<(ItemPlacement Placement, int Order)>();
        foreach (var (node, (room, location)) in keyGraph.ItemNodes)
        {
            if (route.GetItemContents(node) is not Key key)
                continue;

            var itemId = keyGraph.KeyToItemId[key];
            var count = location.Fixed && location.Item == itemId
                ? location.Count ?? 1
                : map.GetItem(itemId)?.Amount ?? 1;
            var placement = new ItemPlacement(location.GetLocationId(room), room.Key, location.Id, itemId, count, IsKey: true);
            var order = route.Log.IndexOf($"Place {key} at {node}", StringComparison.Ordinal);
            placements.Add((placement, order == -1 ? int.MaxValue : order));
        }

        return new KeyRandomizerResult(
            [.. placements.Select(x => x.Placement).OrderBy(x => x.Location, StringComparer.Ordinal)],
            [.. placements.OrderBy(x => x.Order).ThenBy(x => x.Placement.Location, StringComparer.Ordinal).Select(x => x.Placement)]);
    }
}
