#:project ../../src/BioRand.RE0/BioRand.RE0.csproj
#:property PublishAot=false
#:property Nullable=enable

// Builds the item box's files from Resident Evil HD Remaster (RE1HD) into src/BioRand.RE0/data/itembox/,
// where they are embedded in the randomizer (biorand/re0#158): the box archive (model, materials,
// textures and lid motions, biorand/re0#132) and the box list's GUI file and textures (biorand/re0#133).
//
//   dotnet run tools/itembox-data/build.cs -- --re0 <RE0 folder> --re1hd <RE1HD folder>
//
// Each folder is the one with nativePC in it. Both are only read. Run it again after changing
// ItemBoxModel or ItemBoxList; ItemBoxDataTests checks that the files match a fresh build when
// RE0_GAME_DIR and RE1HD_GAME_DIR are set.

using IntelOrca.Biohazard.BioRand;
using IntelOrca.Biohazard.BioRand.RE0.Mod;

string? re0 = null, re1 = null;
for (var i = 0; i < args.Length; i++)
{
    if (i + 1 >= args.Length || args[i + 1].StartsWith("--", StringComparison.Ordinal))
        return Fail($"{args[i]} needs a value.");
    switch (args[i])
    {
        case "--re0": re0 = args[++i]; break;
        case "--re1hd": re1 = args[++i]; break;
        default: return Fail($"Unknown argument {args[i]}.");
    }
}
if (re0 is null || re1 is null)
    return Fail("Usage: dotnet run tools/itembox-data/build.cs -- --re0 <RE0 folder> --re1hd <RE1HD folder>");

IReadOnlyList<(string ModPath, byte[] Data)> files;
try
{
    files = ItemBoxData.Build(re0, re1);
}
catch (RandomizerUserException ex)
{
    return Fail(ex.Message);
}

// Next to this script, whatever the current directory is (set by `dotnet run <file>.cs`).
var scriptDirectory = AppContext.GetData("EntryPointFileDirectoryPath") as string
    ?? throw new InvalidOperationException("Run this with `dotnet run tools/itembox-data/build.cs`.");
var dataDirectory = Path.GetFullPath(Path.Combine(scriptDirectory, "../../src/BioRand.RE0/data", ItemBoxData.Directory));
foreach (var (modPath, data) in files)
{
    var path = Path.Combine(dataDirectory, modPath.Replace('/', Path.DirectorySeparatorChar));
    Directory.CreateDirectory(Path.GetDirectoryName(path)!);
    File.WriteAllBytes(path, data);
    Console.WriteLine($"{path} ({data.Length} bytes)");
}
return 0;

static int Fail(string message)
{
    Console.Error.WriteLine(message);
    return 1;
}
