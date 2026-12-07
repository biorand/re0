using System.Numerics;
using System.Text;
using System.Text.Encodings.Web;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Text.Json.Serialization;

namespace IntelOrca.Biohazard.BioRand.RE0.Rooms;

/// <summary>
/// Deterministic JSON serialization and deserialization for <c>data/rooms/*.json</c> and <c>index.json</c>.
/// </summary>
public static class RoomDataJson
{
    private const int LineWidth = 120;

    private static readonly JsonSerializerOptions CompactSerializerOptions = new()
    {
        Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping,
    };

    private static readonly JsonSerializerOptions ModelSerializerOptions = new()
    {
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        PropertyNameCaseInsensitive = true,
        Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping,
    };

    public static float RoundCoord(float value)
    {
        if (!float.IsFinite(value))
            throw new InvalidDataException($"Non-finite coordinate value: {value}.");
        var rounded = (float)Math.Round(value, 3, MidpointRounding.AwayFromZero);
        return rounded == 0f ? 0f : rounded;
    }

    public static float RoundAngle(float value)
    {
        if (!float.IsFinite(value))
            throw new InvalidDataException($"Non-finite angle value: {value}.");
        var rounded = (float)Math.Round(value, 4, MidpointRounding.AwayFromZero);
        return rounded == 0f ? 0f : rounded;
    }

    public static float[] ToCoordArray(Vector3 v) =>
        [RoundCoord(v.X), RoundCoord(v.Y), RoundCoord(v.Z)];

    public static float[] ToAngleArray(Vector3 v) =>
        [RoundAngle(v.X), RoundAngle(v.Y), RoundAngle(v.Z)];

    public static float[][] ToTriangleArray(Vector3 a, Vector3 b, Vector3 c) =>
        [ToCoordArray(a), ToCoordArray(b), ToCoordArray(c)];

    public static string SerializeIndex(RoomDataIndex index) =>
        Format(SerializeNode(index)) + "\n";

    public static string SerializeRoom(RoomDataDocument room)
    {
        var obj = SerializeNode(room).AsObject();
        return Format(obj) + "\n";
    }

    public static RoomDataIndex DeserializeIndex(string json) =>
        JsonSerializer.Deserialize<RoomDataIndex>(json, ModelSerializerOptions)
        ?? throw new InvalidDataException("Room index JSON is empty.");

    public static RoomDataDocument DeserializeRoom(string json) =>
        JsonSerializer.Deserialize<RoomDataDocument>(json, ModelSerializerOptions)
        ?? throw new InvalidDataException("Room JSON is empty.");

    private static JsonNode SerializeNode<T>(T value)
    {
        var raw = JsonSerializer.SerializeToNode(value, ModelSerializerOptions)
            ?? throw new InvalidOperationException($"Failed to serialize {typeof(T).Name}.");
        NormalizeNumbers(raw);
        return raw;
    }

    /// <summary>
    /// Ensures floating-point values round-trip cleanly without negative zero or binary representation drift.
    /// </summary>
    private static void NormalizeNumbers(JsonNode? node)
    {
        switch (node)
        {
            case JsonObject obj:
                foreach (var kv in obj.ToList())
                {
                    if (TryNormalizeFloatingValue(kv.Value, out var normalized))
                        obj[kv.Key] = normalized;
                    else
                        NormalizeNumbers(kv.Value);
                }
                break;
            case JsonArray arr:
                for (var i = 0; i < arr.Count; i++)
                {
                    if (TryNormalizeFloatingValue(arr[i], out var normalized))
                        arr[i] = normalized;
                    else
                        NormalizeNumbers(arr[i]);
                }
                break;
        }
    }

    private static bool TryNormalizeFloatingValue(JsonNode? node, out JsonNode? normalized)
    {
        normalized = null;
        if (node is not JsonValue val)
            return false;

        if (val.TryGetValue<float>(out var f))
        {
            var clean = Math.Round(f, 4, MidpointRounding.AwayFromZero);
            normalized = JsonValue.Create(clean == 0d ? 0d : clean);
            return true;
        }

        if (val.TryGetValue<double>(out var d) && !val.TryGetValue<long>(out _))
        {
            var clean = Math.Round(d, 4, MidpointRounding.AwayFromZero);
            normalized = JsonValue.Create(clean == 0d ? 0d : clean);
            return true;
        }

        return false;
    }

    private static string Format(JsonNode node)
    {
        var sb = new StringBuilder();
        Write(sb, node, 0);
        return sb.ToString();
    }

    private static void Write(StringBuilder sb, JsonNode? node, int indent)
    {
        if (node is not (JsonObject or JsonArray))
        {
            sb.Append(ToCompact(node));
            return;
        }

        if (indent >= 2 || IsCompactPrimitiveArray(node))
        {
            var compact = ToCompact(node);
            if (indent * 2 + compact.Length <= LineWidth && !ContainsLargeNestedStructure(node))
            {
                sb.Append(compact);
                return;
            }
        }

        if (node is JsonArray { Count: 0 })
        {
            sb.Append("[]");
            return;
        }
        if (node is JsonObject { Count: 0 })
        {
            sb.Append("{}");
            return;
        }

        var pad = new string(' ', (indent + 1) * 2);
        if (node is JsonObject obj)
        {
            sb.Append('{');
            var first = true;
            foreach (var (key, value) in obj)
            {
                sb.Append(first ? "\n" : ",\n")
                    .Append(pad)
                    .Append(JsonSerializer.Serialize(key, CompactSerializerOptions))
                    .Append(": ");
                Write(sb, value, indent + 1);
                first = false;
            }
            sb.Append('\n').Append(' ', indent * 2).Append('}');
        }
        else if (node is JsonArray array)
        {
            sb.Append('[');
            var first = true;
            foreach (var value in array)
            {
                sb.Append(first ? "\n" : ",\n").Append(pad);
                Write(sb, value, indent + 1);
                first = false;
            }
            sb.Append('\n').Append(' ', indent * 2).Append(']');
        }
    }

    private static bool IsCompactPrimitiveArray(JsonNode node)
    {
        if (node is not JsonArray arr || arr.Count == 0)
            return false;
        foreach (var item in arr)
        {
            if (item is JsonObject or JsonArray)
                return false;
        }
        return true;
    }

    private static bool ContainsLargeNestedStructure(JsonNode node)
    {
        if (node is JsonArray arr && arr.Count > 0 && arr[0] is JsonArray inner && inner.Count > 0 && inner[0] is JsonArray)
            return true;
        return false;
    }

    private static string ToCompact(JsonNode? node)
    {
        if (node == null)
            return "null";
        var json = node.ToJsonString(CompactSerializerOptions);
        var sb = new StringBuilder(json.Length + 16);
        var inString = false;
        for (var i = 0; i < json.Length; i++)
        {
            var c = json[i];
            sb.Append(c);
            if (c == '"' && (i == 0 || json[i - 1] != '\\'))
                inString = !inString;
            else if (!inString && (c == ',' || c == ':'))
                sb.Append(' ');
        }
        return sb.ToString();
    }
}
