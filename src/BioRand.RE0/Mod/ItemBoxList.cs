using System.Buffers.Binary;
using System.Text;
using IntelOrca.Biohazard.Mt.Arc;
using static IntelOrca.Biohazard.BioRand.RE0.Mod.ArcData;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

/// <summary>
/// The box list of Resident Evil HD Remaster (RE1HD), shown over the inventory's box window while the item
/// box is open (biorand/re0#133). RE1HD draws its box list with the GUI file <c>other_box</c>: a paper panel
/// of eight rows (icon, name, count), a page label and page arrows. RE0 has the same GUI engine, so the
/// loader shows RE1HD's file with a GUI unit of its own (<c>src/loader/src/enhanced/itemboxscreen.cpp</c>). See the
/// Item Box Screen wiki page.
/// </summary>
/// <remarks>
/// The files go into the mod as loose files (the loader finds them in the mod's <c>nativePC</c> folder);
/// the loader turns the list on when the mod has <see cref="GuiPath"/>. The GUI file needs two changes:
/// RE0 checks the version (RE1HD's is 0x21F13, RE0's 0x22013), and RE1HD's file has no font table
/// (bhd.exe gives its messages their fonts), so RE0's font is added as font 0, the font the file's
/// messages use. The loader lays the file's objects out as RE1HD's item box screen (biorand/re0#160),
/// drawn with <see cref="ItemBoxSheet"/>'s texture in place of the map texture.
/// </remarks>
public static class ItemBoxList
{
    /// <summary>RE1HD's map subscreen archive, relative to <c>nativePC\arc</c>, which has the list's files.</summary>
    public const string Re1hdArc = @"id\e_rom\subscr\map.arc";

    public const string GuiPath = @"id\e_rom\common\gui\sub\other_box";

    /// <summary>
    /// The list's textures: the map texture (texture 1, replaced by <see cref="ItemBoxSheet"/>'s) and a
    /// placeholder for the icons.
    /// </summary>
    public static readonly string[] TexturePaths =
    [
        @"id\e_rom\common\tex\jpn\sub\map\map_00_ID_HQ",
        @"id\e_rom\common\tex\common\dummy\dummy_00_ID",
    ];

    /// <summary>RE0's font, the only one its inventory GUI (<c>ui\20_sub\sub</c>) lists.</summary>
    public const string FontPath = @"ui\00_font\font_eng";

    public const uint GuiType = 0x22948394;     // rGUI (.gui)
    public const uint TextureType = 0x241F5DEB; // rTexture (.tex)

    /// <summary>other_box's header hash (<c>+0x10</c>), which the loader gives when it binds the file.</summary>
    public const uint GuiHash = 0x5407BA04;

    public const uint Re1hdGuiVersion = 0x21F13;
    public const uint Re0GuiVersion = 0x22013;

    private const uint GuiMagic = 0x00495547; // "GUI\0"
    private const int VersionOffset = 4;
    private const int SizeOffset = 8;
    public const int HashOffset = 0x10;
    private const int FontCountOffset = 0x74;
    private const int SectionOffsets = 0xA4; // 32 section offsets
    private const int FontSection = 18;      // entries of 0xC: ?, rFont* (set when loaded), path string offset
    private const int StringSection = 24;
    private const int HeaderSize = SectionOffsets + 32 * 4;

    /// <summary>RE1HD's archives the list's files come from, relative to <c>nativePC\arc</c>.</summary>
    public static readonly string[] Re1hdArcs = [Re1hdArc, ItemBoxSheet.StatusArc, ItemBoxSheet.ItemArc];

    /// <summary>
    /// The list's files from RE1HD's <see cref="Re1hdArc"/>, <see cref="ItemBoxSheet.StatusArc"/> and
    /// <see cref="ItemBoxSheet.ItemArc"/>, as (path relative to <c>nativePC</c>, data): the converted GUI
    /// file (<see cref="ConvertGui"/>, with <see cref="ItemBoxSheet.SetGuiTextureSize"/>), the sheet
    /// texture in place of the map texture, and the icons' placeholder.
    /// </summary>
    public static IReadOnlyList<(string Path, byte[] Data)> BuildFiles(ArcFile mapArc, ArcFile statusArc, ArcFile itemArc,
        ArcFile? re0Arc = null)
    {
        var gui = ConvertGui(GetData(mapArc, GuiPath, GuiType));
        ItemBoxSheet.SetGuiTextureSize(gui);
        var map = GetData(mapArc, TexturePaths[0], TextureType);
        return
        [
            (GuiPath + ".gui", gui),
            (TexturePaths[0] + ".tex", ItemBoxSheet.Build(statusArc, itemArc, map, re0Arc)),
            (TexturePaths[1] + ".tex", GetData(mapArc, TexturePaths[1], TextureType)),
        ];
    }

    /// <summary>
    /// The list's files from RE1HD's install, and RE0's (<paramref name="re0GamePath"/>, if given) for the
    /// frame metal the box screen draws over the inventory's tabs.
    /// </summary>
    public static IReadOnlyList<(string Path, byte[] Data)> BuildFiles(string re1hdGamePath, string? re0GamePath = null)
    {
        ArcFile? re0Arc = null;
        if (re0GamePath != null)
        {
            var name = ItemBoxSheet.Re0Arc.Replace('\\', '/');
            var path = ModBuilder.GetNativePath(re0GamePath, Path.Combine("arc", ItemBoxSheet.Re0Arc));
            if (!File.Exists(path))
                throw new RandomizerUserException($"The item box list needs Resident Evil 0's nativePC/arc/{name}, which is missing.");
            try
            {
                re0Arc = new ArcFile(File.ReadAllBytes(path));
            }
            catch (Exception ex) when (ex is InvalidDataException or NotSupportedException or IOException or UnauthorizedAccessException)
            {
                throw new RandomizerUserException($"Resident Evil 0's nativePC/arc/{name} is not as expected ({ex.Message}).");
            }
        }
        var arcs = new ArcFile[Re1hdArcs.Length];
        for (var i = 0; i < arcs.Length; i++)
        {
            var name = Re1hdArcs[i].Replace('\\', '/');
            var path = ModBuilder.GetNativePath(re1hdGamePath, Path.Combine("arc", Re1hdArcs[i]));
            if (!File.Exists(path))
                throw new RandomizerUserException($"The item box list needs Resident Evil HD Remaster's nativePC/arc/{name}, which is missing.");
            try
            {
                arcs[i] = new ArcFile(File.ReadAllBytes(path));
            }
            catch (Exception ex) when (ex is InvalidDataException or NotSupportedException or IOException or UnauthorizedAccessException)
            {
                throw NotAsExpected(name, ex);
            }
        }
        try
        {
            return BuildFiles(arcs[0], arcs[1], arcs[2], re0Arc);
        }
        // The conversions check their offsets and throw InvalidDataException; anything else from them is a bug.
        catch (InvalidDataException ex)
        {
            throw NotAsExpected("id/e_rom/subscr", ex);
        }
    }

    private static RandomizerUserException NotAsExpected(string name, Exception ex) =>
        new($"Resident Evil HD Remaster's nativePC/arc/{name} is not as expected ({ex.Message}). Check its install folder.");

    /// <summary>
    /// RE1HD's GUI file as RE0 loads it: RE0's version, and a font table with <see cref="FontPath"/> as
    /// font 0. The path goes after the last section (string offsets are relative to the string section
    /// and may point past its end), then the table, 16-byte aligned; the header gets the table's offset,
    /// a font count of 1 and the new file size. Throws for other files, other_box with another header hash included.
    /// </summary>
    public static byte[] ConvertGui(ReadOnlySpan<byte> gui)
    {
        if (gui.Length < HeaderSize || ReadUInt(gui, 0) != GuiMagic || ReadUInt(gui, VersionOffset) != Re1hdGuiVersion)
            throw new InvalidDataException("The box list is not an RE1HD GUI file (version 0x21F13).");
        // The loader draws this exact file (its object indices and texture ids are fixed).
        if (ReadUInt(gui, HashOffset) != GuiHash)
            throw new InvalidDataException($"The box list is not RE1HD's other_box (header hash 0x{ReadUInt(gui, HashOffset):X8}, expected 0x{GuiHash:X8}).");
        if (ReadUInt(gui, FontCountOffset) != 0)
            throw new InvalidDataException("The box list already has fonts.");
        var strings = ReadInt(gui, SectionOffsets + StringSection * 4);
        if (strings < HeaderSize || strings > gui.Length)
            throw new InvalidDataException("The box list's string section is out of range.");

        var path = Encoding.ASCII.GetBytes(FontPath + "\0");
        var pathOffset = gui.Length - strings;
        var table = Align16(gui.Length + path.Length);
        var result = new byte[table + 0x10];
        gui.CopyTo(result);
        path.CopyTo(result, gui.Length);
        WriteUInt(result, VersionOffset, Re0GuiVersion);
        WriteUInt(result, SizeOffset, (uint)result.Length);
        WriteUInt(result, FontCountOffset, 1);
        WriteUInt(result, SectionOffsets + FontSection * 4, (uint)table);
        WriteUInt(result, table + 8, (uint)pathOffset);
        return result;
    }

    private static int Align16(int value) => (value + 15) & ~15;
    private static int ReadInt(ReadOnlySpan<byte> data, int offset) => BinaryPrimitives.ReadInt32LittleEndian(data[offset..]);
    private static uint ReadUInt(ReadOnlySpan<byte> data, int offset) => BinaryPrimitives.ReadUInt32LittleEndian(data[offset..]);
    private static void WriteUInt(byte[] data, int offset, uint value) => BinaryPrimitives.WriteUInt32LittleEndian(data.AsSpan(offset), value);
}
