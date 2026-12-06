namespace IntelOrca.Biohazard.BioRand.RE0.Randomization;

/// <summary>
/// An item placed at a location. <see cref="Location"/> is <c>{room key}/{location id}</c>.
/// An <see cref="ItemId"/> of 0 means the location is left empty.
/// </summary>
public sealed record ItemPlacement(string Location, string Room, int LocationId, int ItemId, int Count, bool IsKey)
{
    public bool IsEmpty => ItemId == 0;
}
