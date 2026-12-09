using System.Text;

namespace IntelOrca.Biohazard.BioRand.RE0.Rooms;

public sealed class ArklayXmlElement(string name)
{
    private readonly List<(string Name, string Value)> _attributes = [];
    private readonly List<ArklayXmlElement> _children = [];

    public string Name { get; } = name;
    public IReadOnlyList<(string Name, string Value)> Attributes => _attributes;
    public IReadOnlyList<ArklayXmlElement> Children => _children;

    public ArklayXmlElement Attr(string name, string? value)
    {
        if (value != null)
            _attributes.Add((name, value));
        return this;
    }

    public ArklayXmlElement Attr(string name, int? value) =>
        Attr(name, value?.ToString(System.Globalization.CultureInfo.InvariantCulture));

    public ArklayXmlElement Add(ArklayXmlElement child)
    {
        _children.Add(child);
        return this;
    }

    public string ToDocument()
    {
        var sb = new StringBuilder();
        sb.Append("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
        Write(sb, 0);
        return sb.ToString();
    }

    private void Write(StringBuilder sb, int depth)
    {
        sb.Append(' ', depth * 2).Append('<').Append(Name);
        foreach (var (name, value) in _attributes)
            sb.Append(' ').Append(name).Append("=\"").Append(Escape(value)).Append('"');
        if (_children.Count == 0)
        {
            sb.Append("/>\n");
            return;
        }
        sb.Append(">\n");
        foreach (var child in _children)
            child.Write(sb, depth + 1);
        sb.Append(' ', depth * 2).Append("</").Append(Name).Append(">\n");
    }

    private static string Escape(string value)
    {
        var sb = new StringBuilder(value.Length);
        foreach (var c in value)
        {
            switch (c)
            {
                case '&': sb.Append("&amp;"); break;
                case '<': sb.Append("&lt;"); break;
                case '>': sb.Append("&gt;"); break;
                case '"': sb.Append("&quot;"); break;
                case '\n': sb.Append("&#10;"); break;
                case '\r': sb.Append("&#13;"); break;
                case '\t': sb.Append("&#9;"); break;
                default: sb.Append(c); break;
            }
        }
        return sb.ToString();
    }
}
