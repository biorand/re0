// Builds the item box's files from Resident Evil HD Remaster (RE1HD) and RE0 into src/loader/res/itembox/, at their
// game paths (nativePC/...), where the loader (Resident Evil 0: Enhanced) embeds them: the box archive (model,
// materials, textures and lid motions, biorand/re0#132) and the box list's GUI file and textures (biorand/re0#133).
//
//   dotnet run --project tools/itembox-data -- --re0 <RE0 folder> --re1hd <RE1HD folder> [--out <folder>]
//
// Each game folder is the one with nativePC in it. Both are only read. --out defaults to src/loader/res/itembox of the
// repository this is run from. Run it again after changing ItemBoxModel, ItemBoxList or ItemBoxSheet;
// ItemBoxDataTests checks that the committed files match a fresh build when RE0_GAME_DIR and RE1HD_GAME_DIR are set.

using IntelOrca.Biohazard.BioRand.RE0.ItemBox;

string? re0 = null, re1 = null, output = null;
for (var i = 0; i < args.Length; i++)
{
    if (i + 1 >= args.Length || args[i + 1].StartsWith("--", StringComparison.Ordinal))
        return Fail($"{args[i]} needs a value.");
    switch (args[i])
    {
        case "--re0": re0 = args[++i]; break;
        case "--re1hd": re1 = args[++i]; break;
        case "--out": output = args[++i]; break;
        default: return Fail($"Unknown argument {args[i]}.");
    }
}
if (re0 is null || re1 is null)
    return Fail("Usage: dotnet run --project tools/itembox-data -- --re0 <RE0 folder> --re1hd <RE1HD folder> [--out <folder>]");

if (output is null)
{
    var root = FindRepositoryRoot();
    if (root is null)
        return Fail("Not run from the repository (no biorand-re0.slnx above the current folder): give --out.");
    output = Path.Combine(root, ItemBoxData.ResDirectory);
}

IReadOnlyList<(string GamePath, byte[] Data)> files;
try
{
    files = ItemBoxData.Build(re0, re1);
}
catch (ItemBoxDataException ex)
{
    return Fail(ex.Message);
}

foreach (var (gamePath, data) in files)
{
    var path = Path.GetFullPath(Path.Combine(output, gamePath.Replace('/', Path.DirectorySeparatorChar)));
    Directory.CreateDirectory(Path.GetDirectoryName(path)!);
    File.WriteAllBytes(path, data);
    Console.WriteLine($"{path} ({data.Length} bytes)");
}
return 0;

static string? FindRepositoryRoot()
{
    foreach (var start in new[] { Directory.GetCurrentDirectory(), AppContext.BaseDirectory })
    {
        for (var dir = new DirectoryInfo(start); dir != null; dir = dir.Parent)
        {
            if (File.Exists(Path.Combine(dir.FullName, "biorand-re0.slnx")))
                return dir.FullName;
        }
    }
    return null;
}

static int Fail(string message)
{
    Console.Error.WriteLine(message);
    return 1;
}
