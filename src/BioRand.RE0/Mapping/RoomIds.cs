namespace IntelOrca.Biohazard.BioRand.RE0.Mapping;

/// <summary>
/// Converts between gameplay room indices (0–174, as used by <c>.loc2</c> room records)
/// and room codes such as <c>tr07</c>. See the Room IDs page on the wiki.
/// </summary>
public static class RoomIds
{
    private static readonly (string Code, int Base)[] Stages =
        [("tr", 0), ("sh", 36), ("dm", 86), ("ch", 99), ("bt", 132), ("pl", 141)];

    public const int GameplayRoomCount = 175;

    public static string GetCode(int index)
    {
        if (index < 0 || index >= GameplayRoomCount)
            throw new ArgumentOutOfRangeException(nameof(index), index, "Not a gameplay room index.");
        var stage = Stages.Last(x => x.Base <= index);
        return $"{stage.Code}{index - stage.Base:x2}";
    }

    public static int GetIndex(string code)
    {
        if (code.Length != 4)
            throw new ArgumentException($"Not a room code: {code}", nameof(code));
        var stage = Stages.FirstOrDefault(x => x.Code == code[..2]);
        if (stage.Code == null)
            throw new ArgumentException($"Unknown stage: {code}", nameof(code));
        return stage.Base + Convert.ToInt32(code[2..], 16);
    }
}
