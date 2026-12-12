using System.Buffers.Binary;
using System.Text;
using IntelOrca.Biohazard.Mt.Arc;

namespace IntelOrca.Biohazard.BioRand.RE0.Mod;

/// <summary>
/// The box list of Resident Evil HD Remaster (RE1HD), shown over the inventory's box window while the item
/// box is open (biorand/re0#133). RE1HD draws its box list with the GUI file <c>other_box</c>: a paper panel
/// of eight rows (icon, name, count), a page label and page arrows. RE0 has the same GUI engine, so the
/// loader shows RE1HD's file with a GUI unit of its own (<c>src/loader/src/itemboxscreen.cpp</c>). See the
/// Item Box Screen wiki page.
/// </summary>
/// <remarks>
/// The files go into the mod as loose files (the loader finds them in the mod's <c>nativePC</c> folder);
/// the loader turns the list on when the mod has <see cref="GuiPath"/>. The GUI file needs two changes:
/// RE0 checks the version (RE1HD's is 0x21F13, RE0's 0x22013), and RE1HD's file has no font table
/// (bhd.exe gives its messages their fonts), so RE0's font is added as font 0, the font the file's
/// messages use.
/// </remarks>
public static class ItemBoxList
{
    /// <summary>RE1HD's map subscreen archive, relative to <c>nativePC\arc</c>, which has the list's files.</summary>
    public const string Re1hdArc = @"id\e_rom\subscr\map.arc";

    public const string GuiPath = @"id\e_rom\common\gui\sub\other_box";

    /// <summary>The list's textures: the panel (in a map texture) and a placeholder for the icons.</summary>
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

    /// <summary>
    /// The list's files from RE1HD's <see cref="Re1hdArc"/>, as (path relative to <c>nativePC</c>, data):
    /// the converted GUI file (<see cref="ConvertGui"/>) and its textures.
    /// </summary>
    public static IReadOnlyList<(string Path, byte[] Data)> BuildFiles(ArcFile re1hdArc)
    {
        var files = new List<(string, byte[])>
        {
            (GuiPath + ".gui", ConvertGui(GetData(re1hdArc, GuiPath, GuiType))),
        };
        foreach (var texture in TexturePaths)
            files.Add((texture + ".tex", GetData(re1hdArc, texture, TextureType)));
        return files;
    }

    public static IReadOnlyList<(string Path, byte[] Data)> BuildFiles(string re1hdGamePath)
    {
        var path = ModBuilder.GetNativePath(re1hdGamePath, Path.Combine("arc", Re1hdArc));
        if (!File.Exists(path))
            throw new RandomizerUserException($"The item box list needs Resident Evil HD Remaster's nativePC/arc/{Re1hdArc.Replace('\\', '/')}, which is missing.");
        try
        {
            return BuildFiles(new ArcFile(File.ReadAllBytes(path)));
        }
        catch (Exception ex) when (ex is InvalidDataException or NotSupportedException or IOException or UnauthorizedAccessException
                                       or ArgumentException or IndexOutOfRangeException)
        {
            throw new RandomizerUserException($"Resident Evil HD Remaster's nativePC/arc/{Re1hdArc.Replace('\\', '/')} is not as expected ({ex.Message}). Check its install folder.");
        }
    }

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

    private static byte[] GetData(ArcFile arc, string path, uint type)
    {
        var index = arc.IndexOf(path, type);
        if (index == -1)
            throw new InvalidDataException($"The archive has no {path} (0x{type:X8}).");
        return arc.GetFileData(index).ToArray();
    }

    private static int Align16(int value) => (value + 15) & ~15;
    private static int ReadInt(ReadOnlySpan<byte> data, int offset) => BinaryPrimitives.ReadInt32LittleEndian(data[offset..]);
    private static uint ReadUInt(ReadOnlySpan<byte> data, int offset) => BinaryPrimitives.ReadUInt32LittleEndian(data[offset..]);
    private static void WriteUInt(byte[] data, int offset, uint value) => BinaryPrimitives.WriteUInt32LittleEndian(data.AsSpan(offset), value);
}
