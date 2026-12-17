using System.Buffers.Binary;
using System.Text;
using System.Text.RegularExpressions;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using IntelOrca.Biohazard.Mt.Arc;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// The item box (biorand/re0#129): the seed's settings and files, and the typewriter messages the loader adds.
/// </summary>
public class ItemBoxTests
{
    private static readonly Mapping.Map RealMap = Mapping.Map.LoadEmbedded();

    private static RandomizerConfiguration Config(string json) =>
        TestMaps.DefaultConfig(RealMap) + RandomizerConfiguration.FromJson(json);

    [Fact]
    public void Options_DefaultIsNone()
    {
        var options = ItemBoxOptions.FromConfiguration(TestMaps.DefaultConfig(RealMap));
        Assert.Equal(ItemBoxMode.None, options.Mode);
        Assert.False(options.Enabled);
        Assert.True(options.List);
    }

    [Theory]
    [InlineData("None", ItemBoxMode.None)]
    [InlineData("Box", ItemBoxMode.Box)]
    [InlineData("box", ItemBoxMode.Box)]
    [InlineData("1", ItemBoxMode.None)]
    // The typewriter box is the loader's Enhanced option now: a profile that still has it places no boxes.
    [InlineData("Typewriter", ItemBoxMode.None)]
    public void Options_ParsesMode(string value, ItemBoxMode expected)
    {
        var options = ItemBoxOptions.FromConfiguration(Config($$"""{"{{ItemBoxOptions.ModeKey}}": "{{value}}"}"""));
        Assert.Equal(expected, options.Mode);
    }

    [Fact]
    public void ConfigurationDefinition_HasItemBoxGroup()
    {
        var definition = Re0ConfigurationDefinition.Create(RealMap);
        var page = Assert.Single(definition.Pages, p => p.Label == "General");
        var group = Assert.Single(page.Groups, g => g.Label == "Item Box");
        // The typewriter box and Leave are the loader's Enhanced options, not the seed's.
        Assert.Equal([ItemBoxOptions.ModeKey, ItemBoxOptions.ListKey], group.Items.Select(x => x.Id ?? "").ToArray());

        var mode = group.Items[0];
        Assert.Equal("dropdown", mode.Type);
        Assert.Equal(nameof(ItemBoxMode.None), mode.Default);
        Assert.Equal(["None", "Box"], mode.Options!);

        var list = group.Items[1];
        Assert.Equal("switch", list.Type);
        Assert.Equal(true, list.Default);
        Assert.Null(group.Warning);
    }

    [Fact]
    public void SeedIni_HasLoaderNames()
    {
        // Only item_box: the loader takes Leave from its own option.
        Assert.Equal("item_box=box\n", new ItemBoxOptions { Mode = ItemBoxMode.Box }.ToModIni());
        Assert.Equal("none", ItemBoxOptions.GetLoaderName(ItemBoxMode.None));
        // Every mode has a loader name, so adding one (#132) can't be forgotten here.
        Assert.All(Enum.GetValues<ItemBoxMode>(), x => Assert.False(string.IsNullOrEmpty(ItemBoxOptions.GetLoaderName(x))));
    }

    /// <summary>
    /// A minimal version 2 GMD: header, name, no labels, then the messages.
    /// </summary>
    private static byte[] MakeGmd(params string[] messages)
    {
        var text = messages.SelectMany(x => Encoding.UTF8.GetBytes(x).Append((byte)0)).ToArray();
        var name = "message_test\0"u8.ToArray();
        var header = new byte[0x28];
        BinaryPrimitives.WriteUInt32LittleEndian(header, GmdFile.Magic);
        BinaryPrimitives.WriteUInt32LittleEndian(header.AsSpan(4), GmdFile.Version2);
        BinaryPrimitives.WriteUInt32LittleEndian(header.AsSpan(8), 1);
        BinaryPrimitives.WriteInt32LittleEndian(header.AsSpan(0x18), messages.Length);
        BinaryPrimitives.WriteInt32LittleEndian(header.AsSpan(0x20), text.Length);
        BinaryPrimitives.WriteInt32LittleEndian(header.AsSpan(0x24), name.Length - 1);
        return [.. header, .. name, .. text];
    }

    [Fact]
    public void Gmd_RoundTrip()
    {
        var data = MakeGmd("Nothing", "Yes", "Über");
        var gmd = new GmdFile(data);
        Assert.Equal(["Nothing", "Yes", "Über"], gmd.Messages);
        Assert.Equal(data, gmd.ToArray());
    }

    [Fact]
    public void Gmd_ChangedMessageUpdatesTextSize()
    {
        var gmd = new GmdFile(MakeGmd("a", "b"));
        gmd.Messages[1] = "longer message";
        var data = gmd.ToArray();
        Assert.Equal(Encoding.UTF8.GetByteCount("a\0longer message\0"), BinaryPrimitives.ReadInt32LittleEndian(data.AsSpan(0x20)));
        Assert.Equal(["a", "longer message"], new GmdFile(data).Messages);
    }

    [Fact]
    public void Gmd_RejectsBadData()
    {
        Assert.Throws<InvalidDataException>(() => new GmdFile(new byte[0x30]));
        var data = MakeGmd("a", "b");
        BinaryPrimitives.WriteInt32LittleEndian(data.AsSpan(0x18), 3);
        Assert.Throws<InvalidDataException>(() => new GmdFile(data));
    }

    private static string[] FakeCommonMessages(string save, string noRibbon)
    {
        var messages = Enumerable.Repeat("Nothing", 156).ToArray();
        messages[ItemBoxMessages.SaveMessage] = save;
        messages[ItemBoxMessages.NoRibbonMessage] = noRibbon;
        messages[ItemBoxMessages.UseLabelMessage] = "Use";
        return messages;
    }

    [Fact]
    public void Patch_AddsChoices()
    {
        var gmd = new GmdFile(MakeGmd(FakeCommonMessages(
            "\r\n<CNTR>There is a typewriter.<PAGE>\r\nRecord data?\r\n<SEL Yes_No>",
            "\r\n<CNTR>There is a typewriter.<PAGE>\r\nIf you have an <RGB 3CFF3C>ink ribbon</RGB>.\r\nyou can save your data.")));
        var english = ItemBoxMessages.Texts.Single(x => x.Language == "eng");
        ItemBoxMessages.Patch(gmd, english);
        Assert.Equal(
            "\r\n<CNTR>There is a typewriter.<PAGE>\r\nRecord data? (<RGB 3CFF3C>Use</RGB>: open the item box)\r\n<SEL Yes_No_Use>",
            gmd.Messages[ItemBoxMessages.SaveMessage]);
        Assert.Equal(
            "\r\n<CNTR>There is a typewriter.<PAGE>\r\nIf you have an <RGB 3CFF3C>ink ribbon</RGB>.\r\nyou can save your data.<PAGE>\r\nOpen the item box?\r\n<SEL Yes_No>",
            gmd.Messages[ItemBoxMessages.NoRibbonMessage]);
    }

    [Fact]
    public void Patch_RefusesUnexpectedMessages()
    {
        var english = ItemBoxMessages.Texts.Single(x => x.Language == "eng");
        // Already patched (or another mod's text): not patched twice.
        var gmd = new GmdFile(MakeGmd(FakeCommonMessages("x<PAGE>\r\nRecord data?\r\n<SEL Yes_No_Use>", "<RGB 3CFF3C>ink</RGB>")));
        Assert.Throws<InvalidDataException>(() => ItemBoxMessages.Patch(gmd, english));
        gmd = new GmdFile(MakeGmd(FakeCommonMessages("x<PAGE>\r\nRecord data?\r\n<SEL Yes_No>", "<RGB 3CFF3C>ink</RGB><SEL Yes_No>")));
        Assert.Throws<InvalidDataException>(() => ItemBoxMessages.Patch(gmd, english));
    }

    [Fact]
    public void Texts_CoverEveryLanguageOnce()
    {
        Assert.Equal(["chS", "chT", "eng", "fre", "ger", "ita", "jpn", "spa"],
            ItemBoxMessages.Texts.Select(x => x.Language).Order(StringComparer.Ordinal).ToArray());
        Assert.All(ItemBoxMessages.Texts, x => Assert.Contains("{0}", x.UseHint));
    }

    [Fact]
    public void Texts_MatchTheLoaders()
    {
        // The loader adds these texts itself (itembox_logic.h, kTypewriterTexts); this copy is the one the game-data
        // test checks against the fonts.
        var dir = new DirectoryInfo(AppContext.BaseDirectory);
        while (dir != null && !File.Exists(Path.Combine(dir.FullName, "biorand-re0.slnx")))
            dir = dir.Parent;
        Assert.NotNull(dir);
        var source = File.ReadAllText(Path.Combine(dir.FullName, "src", "loader", "src", "enhanced", "itembox_logic.h"));
        var start = source.IndexOf("kTypewriterTexts[] = {", StringComparison.Ordinal);
        Assert.True(start >= 0);
        var end = source.IndexOf("\n    };", start, StringComparison.Ordinal);
        var block = string.Join('\n', source[start..end].Split('\n').Skip(1).Select(x => x.Trim()).Where(x => !x.StartsWith("//", StringComparison.Ordinal)));
        var loader = new List<string[]>();
        foreach (Match entry in Regex.Matches(block, @"\{((?:[^{}""]|""(?:[^""\\]|\\.)*"")*)\}"))
        {
            // Each field: adjacent string literals ("a" "b"), each one decoded as C does, separated by commas.
            var fields = new List<string>();
            var current = new List<byte>();
            var any = false;
            foreach (Match token in Regex.Matches(entry.Groups[1].Value, @"""((?:[^""\\]|\\.)*)""|,"))
            {
                if (token.Value == ",")
                {
                    fields.Add(Encoding.UTF8.GetString(current.ToArray()));
                    current.Clear();
                    any = false;
                    continue;
                }
                current.AddRange(DecodeCString(token.Groups[1].Value));
                any = true;
            }
            if (any)
                fields.Add(Encoding.UTF8.GetString(current.ToArray()));
            loader.Add([.. fields]);
        }
        Assert.Equal(ItemBoxMessages.Texts.Count, loader.Count);
        foreach (var text in ItemBoxMessages.Texts)
        {
            var row = Assert.Single(loader, x => x[0] == text.Language);
            Assert.Equal(5, row.Length);
            Assert.Equal(text.UseLabel, row[1]);
            Assert.Equal(text.UseHint, row[2] + "{0}" + row[3]);
            Assert.Equal(text.OpenQuestion, row[4]);
        }
    }

    /// <summary>The bytes of a C string literal's body: UTF-8 text and \xHH escapes (as greedy as C's).</summary>
    private static byte[] DecodeCString(string literal)
    {
        var bytes = new List<byte>();
        for (var i = 0; i < literal.Length; i++)
        {
            if (literal[i] != '\\')
            {
                bytes.AddRange(Encoding.UTF8.GetBytes(literal[i].ToString()));
                continue;
            }
            var c = literal[++i];
            if (c == 'x')
            {
                var hex = new string(literal.Skip(i + 1).TakeWhile(Uri.IsHexDigit).ToArray());
                bytes.Add(Convert.ToByte(hex, 16));
                i += hex.Length;
            }
            else
                bytes.Add((byte)(c switch { 'r' => '\r', 'n' => '\n', _ => c }));
        }
        return [.. bytes];
    }

    [GameDataFact]
    public void GameData_EveryLanguagePatches_WithCharactersTheFontHas()
    {
        // What the loader does to the loaded commonmsg (itembox_logic.h), on the game's own messages: messages 12 and
        // 13 are the ones it expects in every language, and only they change.
        var gamePath = GameData.RequiredDirectory;
        foreach (var text in ItemBoxMessages.Texts)
        {
            var vanilla = new ArcFile(File.ReadAllBytes(ModBuilder.GetNativePath(gamePath, ItemBoxMessages.GetArcPath(text.Language))));
            var commonPath = ItemBoxMessages.GetCommonMessagePath(text.Language);
            var before = new GmdFile(vanilla.GetFileData(vanilla.IndexOf(commonPath, ItemBoxMessages.GmdTypeHash)).Span);
            var after = new GmdFile(vanilla.GetFileData(vanilla.IndexOf(commonPath, ItemBoxMessages.GmdTypeHash)).Span);
            ItemBoxMessages.Patch(after, text);
            for (var i = 0; i < before.Messages.Length; i++)
            {
                if (i is ItemBoxMessages.SaveMessage or ItemBoxMessages.NoRibbonMessage)
                    continue;
                Assert.Equal(before.Messages[i], after.Messages[i]);
            }
            Assert.EndsWith("\r\n<SEL Yes_No_Use>", after.Messages[ItemBoxMessages.SaveMessage]);
            Assert.StartsWith(before.Messages[ItemBoxMessages.NoRibbonMessage], after.Messages[ItemBoxMessages.NoRibbonMessage]);
            Assert.EndsWith("\r\n<SEL Yes_No>", after.Messages[ItemBoxMessages.NoRibbonMessage]);

            // The font only has the characters the language uses: everything we add must already appear
            // in the language's own messages.
            var known = new HashSet<char>();
            for (var i = 0; i < vanilla.Count; i++)
            {
                if (vanilla[i].TypeHash != ItemBoxMessages.GmdTypeHash)
                    continue;
                foreach (var message in new GmdFile(vanilla.GetFileData(i).Span).Messages)
                    known.UnionWith(message);
            }
            var added = string.Format(text.UseHint, text.UseLabel) + text.OpenQuestion;
            Assert.All(added, c => Assert.True(known.Contains(c), $"{text.Language}: '{c}' (U+{(int)c:X4}) is not in the game's {text.Language} text"));
        }
    }

    [GameDataFact]
    public void GameData_UnchangedGmdRoundTrips()
    {
        var arc = new ArcFile(File.ReadAllBytes(ModBuilder.GetNativePath(GameData.RequiredDirectory, ItemBoxMessages.GetArcPath("eng"))));
        for (var i = 0; i < arc.Count; i++)
        {
            if (arc[i].TypeHash != ItemBoxMessages.GmdTypeHash)
                continue;
            var data = arc.GetFileData(i).ToArray();
            Assert.Equal(data, new GmdFile(data).ToArray());
        }
    }

    private static Dictionary<string, byte[]> RandomizeMod(string config) =>
        SeedZip.ReadMod(new Re0Randomizer().Randomize(
            new RandomizerInput { Seed = 129, Configuration = RandomizerConfiguration.FromJson(config) },
            new Re0RandomizerOptions { GameInputPath = GameData.RequiredDirectory }).Assets[0].Data);

    [GameDataFact]
    public void Mod_Box_HasModIniSettingAndNoMessageArcs()
    {
        var files = RandomizeMod($$"""{"{{ItemBoxOptions.ModeKey}}": "Box"}""");
        Assert.EndsWith("\nitem_box=box\n", Encoding.ASCII.GetString(files[Re0Randomizer.ModIniFileName]));
        Assert.Contains(ItemBoxData.BoxArcPath, files.Keys);
        // The loader adds the typewriter's choices itself.
        Assert.DoesNotContain(files.Keys, x => x.StartsWith("nativePC/arc/message/", StringComparison.Ordinal));
    }

    [GameDataFact]
    public void Mod_ListSwitch_AddsOrLeavesOutTheRe1List()
    {
        // The list is in every seed by default: the loader's typewriter box (its Enhanced option) uses it too.
        var listPaths = ItemBoxData.GetListFiles().Select(x => x.ModPath).ToArray();
        Assert.NotEmpty(listPaths);
        var on = RandomizeMod("{}");
        Assert.All(listPaths, x => Assert.Contains(x, on.Keys));
        var off = RandomizeMod($$"""{"{{ItemBoxOptions.ListKey}}": false}""");
        Assert.All(listPaths, x => Assert.DoesNotContain(x, off.Keys));

        // Box mode too: the box model is still there, the list is not.
        var box = RandomizeMod($$"""{"{{ItemBoxOptions.ModeKey}}": "Box", "{{ItemBoxOptions.ListKey}}": false}""");
        Assert.All(listPaths, x => Assert.DoesNotContain(x, box.Keys));
        Assert.Contains(ItemBoxData.BoxArcPath, box.Keys);
    }

    [GameDataFact]
    public void Mod_None_HasNoItemBoxSettingsOrBoxes()
    {
        var files = RandomizeMod("{}");
        Assert.DoesNotContain("item_box", Encoding.ASCII.GetString(files[Re0Randomizer.ModIniFileName]));
        Assert.DoesNotContain("allow_leave", Encoding.ASCII.GetString(files[Re0Randomizer.ModIniFileName]));
        Assert.DoesNotContain(ItemBoxData.BoxArcPath, files.Keys);
        Assert.DoesNotContain(files.Keys, x => x.StartsWith("nativePC/arc/message/", StringComparison.Ordinal));
    }
}
