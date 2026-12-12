#:project ../../src/BioRand.RE0/BioRand.RE0.csproj
#:property PublishAot=false
#:property Nullable=enable

// Makes a test mod with the RE1HD item box model placed in one room (biorand/re0#132).
//
//   dotnet run tools/itembox-model/test-mod.cs -- --re0 <RE0 folder> --re1hd <RE1HD folder>
//       --room <room id> --pos <x>,<y>,<z> [--yaw <radians>] [--param5 <hex>] [--scale <factor>] --out <mod.zip>
//
// --param5 takes hex with or without 0x. The --out folder is created if it is missing.
//
// --scale defaults to ItemBoxModel.DefaultScale (0.5).
//
// The zip holds nativePC/arc/game/ia/ia7f/ia7f.arc (ItemBoxModel.BuildArc: model, materials, textures
// and the lid's motions) and arrange\locfix00 in nativePC/arc/arrange/loctbl.arc with one more uObstacle
// record (type 0x70, subtype 0x9F) for the room. The lid stays closed: only the Box mode's room script
// plays its motions. Positions are room-local, as in the arrange tables. Copy it to <RE0>\mods\biorand.zip with the
// loader and start a new game. Both game folders are only read.

using System.Globalization;
using System.IO.Compression;
using System.Numerics;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.Mt.Arc;
using IntelOrca.Biohazard.Mt.Arrange;

// Every option takes a value; an unknown option, one without a value or one given twice is an error.
string[] known = ["--re0", "--re1hd", "--room", "--pos", "--yaw", "--param5", "--scale", "--out"];
var options = new Dictionary<string, string>();
for (var i = 0; i < args.Length; i++)
{
    var name = args[i];
    if (!known.Contains(name))
        return Fail($"Unknown argument {name}.");
    if (i + 1 >= args.Length || args[i + 1].StartsWith("--", StringComparison.Ordinal))
        return Fail($"{name} needs a value.");
    if (!options.TryAdd(name, args[++i]))
        return Fail($"{name} is given more than once.");
}
string? Arg(string name) => options.GetValueOrDefault(name);
var re0 = Arg("--re0");
var re1 = Arg("--re1hd");
var room = Arg("--room");
var pos = Arg("--pos");
var output = Arg("--out");
if (re0 is null || re1 is null || room is null || pos is null || output is null)
{
    Console.Error.WriteLine("Usage: dotnet run tools/itembox-model/test-mod.cs -- --re0 <RE0 folder> --re1hd <RE1HD folder> --room <room id> --pos <x>,<y>,<z> [--yaw <radians>] [--param5 <hex>] [--scale <factor>] --out <mod.zip>");
    return 1;
}
bool Float(string text, out float value) =>
    float.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out value) && float.IsFinite(value);
int Fail(string message)
{
    Console.Error.WriteLine(message);
    return 1;
}

var posParts = pos.Split(',');
var p = new float[posParts.Length];
if (posParts.Length != 3 || !posParts.Select((x, i) => Float(x.Trim(), out p[i])).All(ok => ok))
    return Fail($"--pos needs three numbers, x,y,z (got {pos}).");
var yaw = 0f;
if (Arg("--yaw") is { } yawArg && !Float(yawArg, out yaw))
    return Fail($"--yaw needs a number of radians (got {yawArg}).");
// 00: collision from the game's obstacle table, as Box mode (needs a Box-mode loader); 08: no collision.
var param5Arg = Arg("--param5") ?? "00";
var param5Hex = param5Arg.StartsWith("0x", StringComparison.OrdinalIgnoreCase) ? param5Arg[2..] : param5Arg;
if (!byte.TryParse(param5Hex, NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out var param5))
    return Fail($"--param5 needs a byte in hex, 00 to FF (got {param5Arg}).");
var scale = ItemBoxModel.DefaultScale;
if (Arg("--scale") is { } scaleArg && (!Float(scaleArg, out scale) || scale <= 0))
    return Fail($"--scale needs a positive number (got {scaleArg}).");
if (!ushort.TryParse(room, NumberStyles.None, CultureInfo.InvariantCulture, out var roomId))
    return Fail($"--room needs a room id, 0 to 65535 (got {room}).");
byte[] naArc;
try
{
    naArc = ItemBoxModel.BuildArc(re0, re1, scale);
}
catch (IntelOrca.Biohazard.BioRand.RandomizerUserException ex)
{
    return Fail(ex.Message);
}

var locPath = ModBuilder.GetNativePath(re0, LocTbl.ArcPath);
var loc = new ArcFile(File.ReadAllBytes(locPath));
var index = Enumerable.Range(0, loc.Count).First(i => loc[i].Path == @"arrange\locfix00");
var locfix = new ArrangeFile(loc.GetFileData(index)).ToBuilder();
var record = new ArrangeBuilderEntry
{
    EntityType = 0x70,
    SubType = ItemBoxModel.ObstacleSubType,
    Param5 = param5,
    Position = new Vector3(p[0], p[1], p[2]),
    Rotation = new Vector3(0, yaw, 0),
};
locfix.GetOrAddRoom(roomId).Entries.Add(record);
var locBuilder = loc.ToBuilder();
locBuilder.Replace(index, locfix.ToArrangeFile().Data.ToArray());

Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(output))!);
File.Delete(output);
using (var zip = ZipFile.Open(output, ZipArchiveMode.Create))
{
    void Add(string name, ReadOnlySpan<byte> data) { using var s = zip.CreateEntry(name).Open(); s.Write(data); }
    Add($"{ModBuilder.NativeDirectory}/{ItemBoxModel.ArcPath.Replace('\\', '/')}", naArc);
    Add($"{ModBuilder.NativeDirectory}/{LocTbl.ArcPath.Replace('\\', '/')}", locBuilder.ToArcFile().Data.Span);
}
Console.WriteLine($"Wrote {output}: {ItemBoxModel.ArcPath} and locfix00 room {room} + {Convert.ToHexString(record.Data)}");
return 0;
