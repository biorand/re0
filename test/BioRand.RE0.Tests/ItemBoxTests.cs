using System.Buffers.Binary;
using System.Text;
using IntelOrca.Biohazard.BioRand.RE0.Mod;
using IntelOrca.Biohazard.BioRand.RE0.Randomization;
using IntelOrca.Biohazard.Mt.Arc;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// The item box (biorand/re0#129): settings, the seed files and the typewriter messages.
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
        Assert.False(options.AllowLeave);
    }

    [Theory]
    [InlineData("Typewriter", ItemBoxMode.Typewriter)]
    [InlineData("typewriter", ItemBoxMode.Typewriter)]
    [InlineData("None", ItemBoxMode.None)]
    [InlineData("Box", ItemBoxMode.Box)]
    [InlineData("1", ItemBoxMode.None)]
    public void Options_ParsesMode(string value, ItemBoxMode expected)
    {
        var options = ItemBoxOptions.FromConfiguration(Config($$"""{"{{ItemBoxOptions.ModeKey}}": "{{value}}"}"""));
        Assert.Equal(expected, options.Mode);
    }

    [Fact]
    public void Options_AllowLeave()
    {
        var options = ItemBoxOptions.FromConfiguration(Config(
            $$"""{"{{ItemBoxOptions.ModeKey}}": "Typewriter", "{{ItemBoxOptions.AllowLeaveKey}}": true}"""));
        Assert.True(options.Enabled);
        Assert.True(options.AllowLeave);
    }

    [Fact]
    public void ConfigurationDefinition_HasItemBoxGroup()
    {
        var definition = Re0ConfigurationDefinition.Create(RealMap);
        var page = Assert.Single(definition.Pages, p => p.Label == "General");
        var group = Assert.Single(page.Groups, g => g.Label == "Item Box");
        Assert.Equal([ItemBoxOptions.ModeKey, ItemBoxOptions.ListKey, ItemBoxOptions.AllowLeaveKey], group.Items.Select(x => x.Id ?? "").ToArray());

        var mode = group.Items[0];
        Assert.Equal("dropdown", mode.Type);
        Assert.Equal(nameof(ItemBoxMode.None), mode.Default);
        Assert.Equal(Enum.GetNames<ItemBoxMode>(), mode.Options);

        var list = group.Items[1];
        Assert.Equal("switch", list.Type);
        Assert.Equal(true, list.Default);
        Assert.Null(group.Warning);

        var leave = group.Items[2];
        Assert.Equal("switch", leave.Type);
        Assert.Equal(false, leave.Default);
    }

    [Fact]
    public void SeedIni_HasLoaderNames()
    {
        var ini = new ItemBoxOptions { Mode = ItemBoxMode.Typewriter, AllowLeave = false }.ToModIni();
        Assert.Contains("item_box=typewriter\n", ini);
        Assert.Contains("allow_leave=0\n", ini);
        ini = new ItemBoxOptions { Mode = ItemBoxMode.Typewriter, AllowLeave = true }.ToModIni();
        Assert.Contains("allow_leave=1\n", ini);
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
    public void BuildArcs_AnyLanguageMissing_IsAUserError()
    {
        var dir = Directory.CreateTempSubdirectory("biorand-itembox-");
        try
        {
            // Every archive but English (empty files: the check comes before any is read).
            foreach (var text in ItemBoxMessages.Texts.Where(x => x.Language != "eng"))
            {
                var path = ModBuilder.GetNativePath(dir.FullName, ItemBoxMessages.GetArcPath(text.Language));
                Directory.CreateDirectory(Path.GetDirectoryName(path)!);
                File.WriteAllBytes(path, []);
            }
            var ex = Assert.Throws<RandomizerUserException>(() => ItemBoxMessages.BuildArcs(dir.FullName));
            Assert.Contains("msg_eng.arc", ex.Message);
            Assert.DoesNotContain("msg_fre.arc", ex.Message);
        }
        finally
        {
            dir.Delete(true);
        }
    }

    [GameDataFact]
    public void GameData_EveryLanguagePatches_WithCharactersTheFontHas()
    {
        var gamePath = GameData.RequiredDirectory;
        var arcs = ItemBoxMessages.BuildArcs(gamePath);
        Assert.Equal(ItemBoxMessages.Texts.Count, arcs.Count);
        foreach (var text in ItemBoxMessages.Texts)
        {
            var vanilla = new ArcFile(File.ReadAllBytes(ModBuilder.GetNativePath(gamePath, ItemBoxMessages.GetArcPath(text.Language))));
            var patched = new ArcFile(arcs[ItemBoxMessages.GetArcPath(text.Language)]);
            Assert.Equal(vanilla.Count, patched.Count);

            var commonPath = ItemBoxMessages.GetCommonMessagePath(text.Language);
            var before = new GmdFile(vanilla.GetFileData(vanilla.IndexOf(commonPath, ItemBoxMessages.GmdTypeHash)).Span);
            var after = new GmdFile(patched.GetFileData(patched.IndexOf(commonPath, ItemBoxMessages.GmdTypeHash)).Span);
            Assert.Equal(before.Messages.Length, after.Messages.Length);
            for (var i = 0; i < before.Messages.Length; i++)
            {
                if (i is ItemBoxMessages.SaveMessage or ItemBoxMessages.NoRibbonMessage)
                    continue;
                Assert.Equal(before.Messages[i], after.Messages[i]);
            }
            Assert.EndsWith("\r\n<SEL Yes_No_Use>", after.Messages[ItemBoxMessages.SaveMessage]);
            Assert.StartsWith(before.Messages[ItemBoxMessages.NoRibbonMessage], after.Messages[ItemBoxMessages.NoRibbonMessage]);
            Assert.EndsWith("\r\n<SEL Yes_No>", after.Messages[ItemBoxMessages.NoRibbonMessage]);

            // Every other entry is unchanged.
            for (var i = 0; i < vanilla.Count; i++)
            {
                if (vanilla[i].Path == patched[i].Path && vanilla[i].Path != commonPath)
                    Assert.True(vanilla.GetCompressedData(i).Span.SequenceEqual(patched.GetCompressedData(i).Span), vanilla[i].Path);
            }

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
    public void Mod_Typewriter_HasModIniSettingsAndMessageArcs()
    {
        var files = RandomizeMod($$"""{"{{ItemBoxOptions.ModeKey}}": "Typewriter"}""");
        Assert.EndsWith("\nitem_box=typewriter\nallow_leave=0\n", Encoding.ASCII.GetString(files[Re0Randomizer.ModIniFileName]));
        Assert.DoesNotContain("seed.ini", files.Keys);
        foreach (var text in ItemBoxMessages.Texts)
            Assert.Contains($"nativePC/arc/message/msg_{text.Language}.arc", files.Keys);
    }

    [GameDataFact]
    public void Mod_ListSwitch_AddsOrLeavesOutTheRe1List()
    {
        var listPaths = ItemBoxData.GetListFiles().Select(x => x.ModPath).ToArray();
        Assert.NotEmpty(listPaths);
        var on = RandomizeMod($$"""{"{{ItemBoxOptions.ModeKey}}": "Typewriter"}""");
        Assert.All(listPaths, x => Assert.Contains(x, on.Keys));
        var off = RandomizeMod($$"""{"{{ItemBoxOptions.ModeKey}}": "Typewriter", "{{ItemBoxOptions.ListKey}}": false}""");
        Assert.All(listPaths, x => Assert.DoesNotContain(x, off.Keys));
        Assert.Contains("item_box=typewriter", Encoding.ASCII.GetString(off[Re0Randomizer.ModIniFileName]));

        // Box mode too: the box model is still there, the list is not.
        var box = RandomizeMod($$"""{"{{ItemBoxOptions.ModeKey}}": "Box", "{{ItemBoxOptions.ListKey}}": false}""");
        Assert.All(listPaths, x => Assert.DoesNotContain(x, box.Keys));
        Assert.Contains(ItemBoxData.BoxArcPath, box.Keys);
    }

    [GameDataFact]
    public void Mod_None_HasNoItemBoxFiles()
    {
        var files = RandomizeMod("{}");
        Assert.DoesNotContain("item_box", Encoding.ASCII.GetString(files[Re0Randomizer.ModIniFileName]));
        Assert.DoesNotContain(files.Keys, x => x.StartsWith("nativePC/arc/message/", StringComparison.Ordinal));
    }
}
