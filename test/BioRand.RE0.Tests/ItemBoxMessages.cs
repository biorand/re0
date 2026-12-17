using IntelOrca.Biohazard.BioRand.RE0.Mod;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// The typewriter messages of the typewriter item box (biorand/re0#129), in every language the game ships. The
/// loader adds them to the loaded <c>commonmsg</c> itself (<c>kTypewriterTexts</c> and <c>PatchSaveQuestion</c> /
/// <c>PatchNoRibbon</c> in <c>src/loader/src/enhanced/itembox_logic.h</c>), since the typewriter box became its
/// Enhanced option; the generator used to patch them into the seed's <c>msg_&lt;lang&gt;.arc</c>. This copy checks the
/// loader's: the same texts (<see cref="ItemBoxTests"/>), and every character in the game's font for its language
/// (a game-data test). The changes:
/// <list type="bullet">
/// <item>message 12 (ink ribbon): "Record data?" with <c>&lt;SEL Yes_No_Use&gt;</c>; "Use" opens the box.</item>
/// <item>message 13 (no ink ribbon): the vanilla text, then a page asking to open the box with
/// <c>&lt;SEL Yes_No&gt;</c>.</item>
/// </list>
/// </summary>
public static class ItemBoxMessages
{
    public const string ArcDirectory = @"arc\message";
    public const uint GmdTypeHash = 0x242BB29A; // rGUIMessage

    /// <summary>"There is a typewriter. / Record data?" with Yes/No.</summary>
    public const int SaveMessage = 12;

    /// <summary>"There is a typewriter. / If you have an ink ribbon, you can save your data."</summary>
    public const int NoRibbonMessage = 13;

    /// <summary>The "Use" choice label in <c>commonmsg</c>, shown for the third choice of <c>Yes_No_Use</c>.</summary>
    public const int UseLabelMessage = 99;

    private const string Green = "<RGB 3CFF3C>";
    private const string EndColor = "</RGB>";

    public sealed record Text(string Language, string UseLabel, string UseHint, string OpenQuestion);

    /// <summary>
    /// The added text per language: the game's "Use" label, the hint put right after the save question
    /// (starting with a space where the language puts one there), and the question shown without an
    /// ink ribbon.
    /// </summary>
    public static IReadOnlyList<Text> Texts { get; } =
    [
        new("eng", "Use", " ({0}: open the item box)", "Open the item box?"),
        new("fre", "Utiliser", " ({0} : ouvrir la malle)", "Ouvrir la malle ?"),
        new("ger", "Verwenden", " ({0}: Kiste öffnen)", "Die Kiste öffnen?"),
        new("ita", "Usa", " ({0}: apri il baule)", "Aprire il baule?"),
        new("spa", "Usar", " ({0}: abrir el baúl)", "¿Abrir el baúl?"),
        new("jpn", "使う", "（{0}：アイテムボックスを開く）", "アイテムボックスを開きますか？"),
        new("chS", "使用", "（{0}：打开道具箱）", "打开道具箱？"),
        new("chT", "使用", "（{0}：打開道具箱）", "打開道具箱？"),
    ];

    public static string GetArcPath(string language) => $@"{ArcDirectory}\msg_{language}.arc";

    public static string GetCommonMessagePath(string language) => $@"message\message_commonmsg_{language}";

    /// <summary>
    /// Changes messages 12 and 13 of a vanilla <c>commonmsg</c>.
    /// </summary>
    public static void Patch(GmdFile gmd, Text text)
    {
        var messages = gmd.Messages;
        if (messages.Length <= UseLabelMessage)
            throw new InvalidDataException("commonmsg has too few messages.");
        if (messages[UseLabelMessage] != text.UseLabel)
            throw new InvalidDataException($"commonmsg_{text.Language}: message {UseLabelMessage} is '{messages[UseLabelMessage]}', expected '{text.UseLabel}'.");

        // 12: "<first page><PAGE>\r\nRecord data?\r\n<SEL Yes_No>". The game shows the text of a page
        // with choices on one line (a line break there is dropped), so the hint goes right after the
        // question.
        const string yesNo = "<SEL Yes_No>";
        var save = messages[SaveMessage];
        if (!save.Contains("<PAGE>", StringComparison.Ordinal) || !save.EndsWith("\r\n" + yesNo, StringComparison.Ordinal))
            throw new InvalidDataException($"commonmsg_{text.Language}: message {SaveMessage} is not the typewriter's save question.");
        var hint = string.Format(text.UseHint, Green + text.UseLabel + EndColor);
        messages[SaveMessage] = $"{save[..^(yesNo.Length + 2)]}{hint}\r\n<SEL Yes_No_Use>";

        // 13: the vanilla text, then a page with the box question.
        var noRibbon = messages[NoRibbonMessage];
        if (noRibbon.Contains("<SEL", StringComparison.Ordinal) || !noRibbon.Contains(Green, StringComparison.Ordinal))
            throw new InvalidDataException($"commonmsg_{text.Language}: message {NoRibbonMessage} is not the typewriter's ink ribbon message.");
        messages[NoRibbonMessage] = $"{noRibbon}<PAGE>\r\n{text.OpenQuestion}\r\n{yesNo}";
    }
}
