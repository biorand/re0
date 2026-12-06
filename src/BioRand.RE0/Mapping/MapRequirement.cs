using System.Text.RegularExpressions;

namespace IntelOrca.Biohazard.BioRand.RE0.Mapping;

public enum MapRequirementKind
{
    Item,
    Flag,
    Room,
    Character,
    Together,
}

/// <summary>
/// A requirement such as <c>item(40)</c>, <c>flag(power)</c>, <c>room(hall)</c>,
/// <c>character(billy)</c> or <c>together(cave-in)</c>.
/// </summary>
public readonly partial record struct MapRequirement(MapRequirementKind Kind, string Value)
{
    [GeneratedRegex(@"^([a-z]+)\(([^()]+)\)$")]
    private static partial Regex Pattern();

    public static MapRequirement Parse(string input)
    {
        if (TryParse(input, out var result))
            return result;
        throw new MapException($"Invalid requirement: '{input}'");
    }

    public static bool TryParse(string input, out MapRequirement result)
    {
        var m = Pattern().Match(input);
        if (m.Success && Enum.TryParse<MapRequirementKind>(m.Groups[1].Value, ignoreCase: true, out var kind))
        {
            result = new MapRequirement(kind, m.Groups[2].Value);
            return true;
        }
        result = default;
        return false;
    }

    public int ItemId => Kind == MapRequirementKind.Item
        ? int.Parse(Value)
        : throw new InvalidOperationException("Not an item requirement");

    public override string ToString() => $"{Kind.ToString().ToLowerInvariant()}({Value})";
}
