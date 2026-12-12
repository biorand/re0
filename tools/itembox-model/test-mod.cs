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

string? Arg(string name) { var i = Array.IndexOf(args, name); return i >= 0 && i + 1 < args.Length ? args[i + 1] : null; }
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
var p = pos.Split(',').Select(x => float.Parse(x, CultureInfo.InvariantCulture)).ToArray();
if (p.Length != 3)
{
    Console.Error.WriteLine($"--pos needs three numbers, x,y,z (got {pos}).");
    return 1;
}
var yaw = float.Parse(Arg("--yaw") ?? "0", CultureInfo.InvariantCulture);
// 00: collision from the game's obstacle table, as Box mode (needs a Box-mode loader); 08: no collision.
var param5Arg = Arg("--param5") ?? "00";
if (param5Arg.StartsWith("0x", StringComparison.OrdinalIgnoreCase))
    param5Arg = param5Arg[2..];
var param5 = byte.Parse(param5Arg, NumberStyles.HexNumber, CultureInfo.InvariantCulture);

var scale = Arg("--scale") is { } scaleArg ? float.Parse(scaleArg, CultureInfo.InvariantCulture) : ItemBoxModel.DefaultScale;
var naArc = ItemBoxModel.BuildArc(re0, re1, scale);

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
locfix.GetOrAddRoom(ushort.Parse(room, CultureInfo.InvariantCulture)).Entries.Add(record);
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
