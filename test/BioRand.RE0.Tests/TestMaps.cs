using System.Text.Json;
using System.Text.Json.Nodes;
using IntelOrca.Biohazard.BioRand.RE0.Mapping;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

internal static class TestMaps
{
    public static string SampleJson => File.ReadAllText(Path.Combine(AppContext.BaseDirectory, "data", "sample-map.json"));

    public static Map Sample => Map.FromJson(SampleJson);

    /// <summary>
    /// Loads the sample map after applying a change to its JSON.
    /// </summary>
    public static Map ModifySample(Action<JsonObject> modify)
    {
        var options = new JsonDocumentOptions { CommentHandling = JsonCommentHandling.Skip, AllowTrailingCommas = true };
        var root = JsonNode.Parse(SampleJson, documentOptions: options)!.AsObject();
        modify(root);
        return Map.FromJson(root.ToJsonString());
    }

    public static RandomizerConfiguration DefaultConfig(Map map) =>
        Re0ConfigurationDefinition.Create(map).GetDefault();
}
