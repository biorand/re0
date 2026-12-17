using System.Buffers.Binary;
using System.Text;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// A message file (<c>rGUIMessage</c>, <c>.gmd</c>, version 2) inside <c>msg_&lt;lang&gt;.arc</c>, for
/// <see cref="ItemBoxMessages"/>: only the message texts are read and changed; the header, the labels and their hash
/// table are kept as they are. See the Item Box wiki page.
/// </summary>
/// <remarks>
/// <code>
/// 0x00 char magic[4]       "GMD\0"
/// 0x04 u32  version        0x00010302
/// 0x08 u32  language
/// 0x0C u64  (unknown)
/// 0x14 u32  labelCount
/// 0x18 u32  messageCount
/// 0x1C u32  labelTextSize
/// 0x20 u32  messageTextSize  the messages: the last messageTextSize bytes of the file
/// 0x24 u32  nameLength       then the name and its NUL, the label entries and the label text
/// </code>
/// The messages are UTF-8, each ended by a NUL, in message index order. Labels refer to messages by
/// index, not by offset, so a message can change length if <c>messageTextSize</c> is updated.
/// </remarks>
public sealed class GmdFile
{
    public const uint Magic = 0x00444D47; // "GMD\0"
    public const uint Version2 = 0x00010302;
    private const int MessageCountOffset = 0x18;
    private const int MessageTextSizeOffset = 0x20;
    private const int HeaderSize = 0x28;

    private readonly byte[] _prefix;

    public string[] Messages { get; }

    public GmdFile(ReadOnlySpan<byte> data)
    {
        if (data.Length < HeaderSize || BinaryPrimitives.ReadUInt32LittleEndian(data) != Magic)
            throw new InvalidDataException("Not a GMD file.");
        var version = BinaryPrimitives.ReadUInt32LittleEndian(data[4..]);
        if (version != Version2)
            throw new InvalidDataException($"Unsupported GMD version 0x{version:X8}.");
        var count = BinaryPrimitives.ReadInt32LittleEndian(data[MessageCountOffset..]);
        var textSize = BinaryPrimitives.ReadInt32LittleEndian(data[MessageTextSizeOffset..]);
        if (count < 0 || textSize < 0 || textSize > data.Length - HeaderSize)
            throw new InvalidDataException("Bad GMD message table.");

        var text = data[^textSize..];
        _prefix = data[..^textSize].ToArray();
        var messages = new List<string>(count);
        var start = 0;
        for (var i = 0; i < text.Length; i++)
        {
            if (text[i] != 0)
                continue;
            messages.Add(Encoding.UTF8.GetString(text[start..i]));
            start = i + 1;
        }
        if (start != text.Length || messages.Count != count)
            throw new InvalidDataException($"GMD has {messages.Count} messages, expected {count}.");
        Messages = [.. messages];
    }

    public byte[] ToArray()
    {
        using var ms = new MemoryStream();
        ms.Write(_prefix);
        var textStart = ms.Length;
        foreach (var message in Messages)
        {
            if (message.Contains('\0'))
                throw new InvalidOperationException("A message can not contain NUL.");
            ms.Write(Encoding.UTF8.GetBytes(message));
            ms.WriteByte(0);
        }
        var result = ms.ToArray();
        BinaryPrimitives.WriteInt32LittleEndian(result.AsSpan(MessageTextSizeOffset), (int)(result.Length - textStart));
        BinaryPrimitives.WriteInt32LittleEndian(result.AsSpan(MessageCountOffset), Messages.Length);
        return result;
    }
}
