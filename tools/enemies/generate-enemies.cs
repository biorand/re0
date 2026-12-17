#:project ../../src/BioRand.RE0/BioRand.RE0.csproj
#:property PublishAot=false
#:property Nullable=enable

// Generates src/BioRand.RE0/data/enemies.json, the vanilla enemy records of arrange\loctbl0100 (Normal),
// read from the game's nativePC/arc/arrange/loctbl.arc. The enemy randomizer reads this copy, so it
// needs no game files.
//
// Usage (from the repository root):
//   dotnet run tools/enemies/generate-enemies.cs -- --game <RE0 install folder> [--out <path>]
//
// The game folder is only read.

using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using IntelOrca.Biohazard.Mt.Arc;
using IntelOrca.Biohazard.Mt.Arrange;
using IntelOrca.Biohazard.Mt.Collision;

string? gamePath = null;
string? outputPath = null;
for (var i = 0; i < args.Length - 1; i++)
{
    if (args[i] == "--game")
        gamePath = args[++i];
    else if (args[i] == "--out")
        outputPath = args[++i];
}
if (gamePath == null)
{
    Console.Error.WriteLine("Usage: dotnet run tools/enemies/generate-enemies.cs -- --game <RE0 install folder> [--out <path>]");
    return 1;
}
outputPath ??= Path.Combine(FindRepositoryRoot(), "src", "BioRand.RE0", "data", "enemies.json");

var arcPath = Path.Combine(gamePath, "nativePC", LocTbl.ArcPath.Replace('\\', Path.DirectorySeparatorChar));
if (!File.Exists(arcPath))
{
    Console.Error.WriteLine($"Not found: {arcPath}");
    return 1;
}

var arc = new ArcFile(File.ReadAllBytes(arcPath));
var table = EnemyTable.FromArrangeFile(
    new ArrangeFile(arc.GetFileData(LocTbl.WithExtension(LocTbl.Normal))),
    room => LoadRoomCollision(gamePath, room));
File.WriteAllText(outputPath, table.ToJson(LocTbl.Normal));
Console.WriteLine($"Wrote {table.Records.Length} enemy records in {table.Rooms.Count()} rooms to {outputPath}");
return 0;

static RoomCollision LoadRoomCollision(string gamePath, string room)
{
    var sceneArcPath = Path.Combine(gamePath, "nativePC", RoomCollision.GetSceneArcRelativePath(room));
    if (!File.Exists(sceneArcPath))
        throw new FileNotFoundException($"Missing scene archive for room {room}.", sceneArcPath);

    return RoomCollision.FromSceneArc(new ArcFile(File.ReadAllBytes(sceneArcPath)), room);
}

static string FindRepositoryRoot()
{
    var dir = new DirectoryInfo(Directory.GetCurrentDirectory());
    while (dir != null && !File.Exists(Path.Combine(dir.FullName, "biorand-re0.slnx")))
        dir = dir.Parent;
    return dir?.FullName ?? throw new InvalidOperationException("Run from inside the repository.");
}
