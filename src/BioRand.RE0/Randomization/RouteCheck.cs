using IntelOrca.Biohazard.BioRand.Routing;

namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

/// <summary>
/// Plays a route through with the keys it placed, like <see cref="Route.Solve"/>, but an edge also
/// needs the nodes it requires (flags, rooms, characters) when it takes a key. <see cref="Route.Solve"/>
/// opens such an edge with the key alone, and the route finder can wrongly count a flag as reached
/// when it comes back from a one-way door (it works out what every way there needs over the whole
/// graph), so on the door randomizer's graphs a route can need a flag before the key that sets it.
/// </summary>
internal static class RouteCheck
{
    /// <summary>
    /// Whether every edge of the graph can be opened, in some order, from the start.
    /// </summary>
    public static bool CanComplete(Route route)
    {
        var graph = route.Graph;
        var visited = new HashSet<Node>();
        var next = new HashSet<Edge>();
        var keys = new Dictionary<Key, int>();

        void VisitNode(Node node)
        {
            if (!visited.Add(node))
                return;
            if (route.GetItemContents(node) is Key key)
                keys[key] = keys.GetValueOrDefault(key) + 1;
            foreach (var edge in graph.GetApplicableEdgesFrom(node))
            {
                if (!visited.Contains(edge.Source) || !visited.Contains(edge.Destination))
                    next.Add(edge);
            }
        }

        void Open(Edge edge)
        {
            next.Remove(edge);
            VisitNode(edge.Source);
            VisitNode(edge.Destination);
        }

        bool CanOpen(Edge edge) =>
            edge.RequiredNodes.All(visited.Contains) &&
            edge.RequiredKeys.GroupBy(x => x).All(x => keys.GetValueOrDefault(x.Key) >= x.Count());

        VisitNode(graph.Start);
        while (true)
        {
            // Everything that needs no key, then everything whose keys are not used up, then one
            // edge that uses up keys, so keys found behind it count for the next one.
            var open = next.Where(CanOpen).OrderBy(x => x).ToArray();
            if (open.Length == 0)
                break;
            var free = open.Where(x => x.RequiredKeys.All(k => k.Kind != KeyKind.Consumable)).ToArray();
            if (free.Length != 0)
            {
                foreach (var edge in free)
                    Open(edge);
                continue;
            }

            var consume = open[0];
            foreach (var key in consume.RequiredKeys.Where(x => x.Kind == KeyKind.Consumable))
                keys[key]--;
            Open(consume);
        }
        return next.Count == 0;
    }
}
