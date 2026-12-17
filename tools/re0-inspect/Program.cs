// re0-inspect: reads (and with --write, writes) a running re0hd.exe's memory from outside, with
// ReadProcessMemory. It needs nothing from the game or the loader, so it also works while a game is hung.
// Jan 28 2025 re0hd.exe: 32-bit, base 0x400000, no ASLR. The co-op view reads the loader's exported
// EnhancedDebugState (dinput8.dll). See the wiki page Co-op ("Tools: re0-inspect").
//
//   re0-inspect -p A players                 A/B = the re0hd.exe under <RE0_COOP_ROOT>\A or \B (default F:\re0-coop), or a pid
//   re0-inspect -p B "i32 [[0xDCBF3C]+0x2C]+0x1030" ; phase ; event
//   re0-inspect diff A B flags               where the two games differ (a view, or "<expr> <len>")
//   re0-inspect -p A watch player.hp 100     prints each change (Ctrl+C or -t <sec> stops)
//   re0-inspect -p A -                       commands from stdin, one per line (one process for many reads)
//   re0-inspect -p A --write setflag 2 1     writes only with --write, and only to a game under the co-op root

using System.ComponentModel;
using System.Diagnostics;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Text;

namespace IntelOrca.Biohazard.BioRand.RE0.Inspect;

internal static class Native
{
    public const uint PROCESS_VM_READ = 0x10, PROCESS_VM_WRITE = 0x20, PROCESS_VM_OPERATION = 0x8, PROCESS_QUERY_LIMITED_INFORMATION = 0x1000;
    [DllImport("kernel32.dll", SetLastError = true)] public static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
    [DllImport("kernel32.dll", SetLastError = true)] public static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32.dll", SetLastError = true)] public static extern bool ReadProcessMemory(IntPtr h, IntPtr addr, byte[] buf, IntPtr size, out IntPtr read);
    [DllImport("kernel32.dll", SetLastError = true)] public static extern bool WriteProcessMemory(IntPtr h, IntPtr addr, byte[] buf, IntPtr size, out IntPtr written);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)] public static extern bool QueryFullProcessImageName(IntPtr h, int flags, StringBuilder name, ref int size);
    [StructLayout(LayoutKind.Sequential)]
    public struct MEMORY_BASIC_INFORMATION { public IntPtr BaseAddress, AllocationBase; public uint AllocationProtect; public IntPtr RegionSize; public uint State, Protect, Type; }
    [DllImport("kernel32.dll", SetLastError = true)] public static extern IntPtr VirtualQueryEx(IntPtr h, IntPtr addr, out MEMORY_BASIC_INFORMATION mbi, IntPtr len);
    [DllImport("psapi.dll", SetLastError = true)] public static extern bool EnumProcessModulesEx(IntPtr h, IntPtr[] mods, int cb, out int needed, uint filter);
    [DllImport("psapi.dll", SetLastError = true, CharSet = CharSet.Unicode)] public static extern uint GetModuleFileNameEx(IntPtr h, IntPtr mod, StringBuilder name, int size);
}

internal sealed class Game : IDisposable
{
    public readonly int Pid;
    public readonly string Path;
    public readonly string Label;
    readonly IntPtr _h;
    readonly bool _canWrite;

    public Game(int pid, string label, bool write)
    {
        Pid = pid;
        Label = label;
        uint access = Native.PROCESS_VM_READ | Native.PROCESS_QUERY_LIMITED_INFORMATION;
        Path = ImagePath(pid);
        if (write)
        {
            if (!Program.UnderCoopRoot(Path))
                throw new InvalidOperationException($"refusing to write to {Path}: only games under {Program.CoopRoot} are writable");
            access |= Native.PROCESS_VM_WRITE | Native.PROCESS_VM_OPERATION;
        }
        _h = Native.OpenProcess(access, false, pid);
        if (_h == IntPtr.Zero)
            throw new Win32Exception(Marshal.GetLastWin32Error(), $"OpenProcess({pid})");
        _canWrite = write;
    }

    public static string ImagePath(int pid)
    {
        var h = Native.OpenProcess(Native.PROCESS_QUERY_LIMITED_INFORMATION, false, pid);
        if (h == IntPtr.Zero)
            return "";
        try
        {
            var sb = new StringBuilder(1024);
            int n = sb.Capacity;
            return Native.QueryFullProcessImageName(h, 0, sb, ref n) ? sb.ToString() : "";
        }
        finally { Native.CloseHandle(h); }
    }

    public void Dispose() => Native.CloseHandle(_h);

    public byte[]? TryRead(uint addr, int len)
    {
        if (len <= 0 || addr < 0x10000)
            return null;
        var buf = new byte[len];
        return Native.ReadProcessMemory(_h, (IntPtr)addr, buf, len, out var got) && got == len ? buf : null;
    }
    public byte[] Read(uint addr, int len) => TryRead(addr, len) ?? throw new InvalidOperationException($"can't read {len} bytes at 0x{addr:X8}");
    public uint U32(uint a) => BitConverter.ToUInt32(Read(a, 4));
    public int I32(uint a) => BitConverter.ToInt32(Read(a, 4));
    public ushort U16(uint a) => BitConverter.ToUInt16(Read(a, 2));
    public byte U8(uint a) => Read(a, 1)[0];
    public float F32(uint a) => BitConverter.ToSingle(Read(a, 4));
    public uint P(uint a) => a == 0 ? 0 : (TryRead(a, 4) is { } b ? BitConverter.ToUInt32(b) : 0);
    public int I32Or(uint a, int d) => TryRead(a, 4) is { } b ? BitConverter.ToInt32(b) : d;
    public uint U32Or(uint a, uint d) => TryRead(a, 4) is { } b ? BitConverter.ToUInt32(b) : d;
    public float F32Or(uint a, float d) => TryRead(a, 4) is { } b ? BitConverter.ToSingle(b) : d;
    public string CStr(uint a, int max)
    {
        var b = TryRead(a, max);
        if (b == null)
            return "";
        int n = Array.IndexOf(b, (byte)0);
        return Encoding.ASCII.GetString(b, 0, n < 0 ? max : n);
    }

    public void Write(uint addr, byte[] bytes)
    {
        if (!_canWrite)
            throw new InvalidOperationException("writes need --write");
        if (!Native.WriteProcessMemory(_h, (IntPtr)addr, bytes, bytes.Length, out var n) || n != bytes.Length)
            throw new Win32Exception(Marshal.GetLastWin32Error(), $"WriteProcessMemory(0x{addr:X8})");
    }

    // Committed private read/write memory (the heaps), for finding objects by their vtable.
    public IEnumerable<(uint start, uint size)> HeapRegions()
    {
        ulong a = 0x10000;
        while (a < 0xFFFF0000)
        {
            if (Native.VirtualQueryEx(_h, (IntPtr)(long)a, out var m, Marshal.SizeOf<Native.MEMORY_BASIC_INFORMATION>()) == IntPtr.Zero)
                yield break;
            ulong size = (ulong)m.RegionSize.ToInt64();
            if (m.State == 0x1000 && m.Type == 0x20000 && (m.Protect & 0x04) != 0) // MEM_COMMIT, MEM_PRIVATE, PAGE_READWRITE
                yield return ((uint)a, (uint)size);
            a = (ulong)m.BaseAddress.ToInt64() + Math.Max(size, 0x1000);
        }
    }

    // Objects whose first dword is `vtable` (4-aligned), optionally checked by `valid`.
    public List<uint> FindByVtable(uint vtable, Func<uint, bool>? valid = null, int max = 8)
    {
        var found = new List<uint>();
        foreach (var (start, size) in HeapRegions())
        {
            for (uint o = 0; o < size && found.Count < max; o += 0x100000)
            {
                int len = (int)Math.Min(0x100000u, size - o);
                var b = TryRead(start + o, len);
                if (b == null) continue;
                var span = MemoryMarshal.Cast<byte, uint>(b.AsSpan(0, len & ~3));
                for (int i = 0; i < span.Length; i++)
                    if (span[i] == vtable && (valid == null || valid(start + o + (uint)i * 4)))
                        found.Add(start + o + (uint)i * 4);
            }
            if (found.Count >= max) break;
        }
        return found;
    }

    // A loaded module's base (32-bit modules of a WOW64 process included).
    public uint ModuleBase(string fileName)
    {
        var mods = new IntPtr[1024];
        if (!Native.EnumProcessModulesEx(_h, mods, mods.Length * IntPtr.Size, out int needed, 0x03))
            return 0;
        var sb = new StringBuilder(1024);
        for (int i = 0; i < Math.Min(needed / IntPtr.Size, mods.Length); i++)
        {
            sb.Clear();
            Native.GetModuleFileNameEx(_h, mods[i], sb, sb.Capacity);
            if (string.Equals(System.IO.Path.GetFileName(sb.ToString()), fileName, StringComparison.OrdinalIgnoreCase))
                return (uint)mods[i].ToInt64();
        }
        return 0;
    }

    // An export's address, from the module's export table in memory.
    public uint Export(uint module, string name)
    {
        if (module == 0)
            return 0;
        uint pe = module + U32(module + 0x3C);
        uint dir = U32(pe + 0x78), size = U32(pe + 0x7C);
        if (dir == 0)
            return 0;
        uint ed = module + dir;
        uint count = U32(ed + 0x18), names = module + U32(ed + 0x20), funcs = module + U32(ed + 0x1C), ords = module + U32(ed + 0x24);
        for (uint i = 0; i < count; i++)
            if (CStr(module + U32(names + i * 4), 64) == name)
                return module + U32(funcs + U16(ords + i * 2) * 4u);
        return 0;
    }
}

// Expressions: numbers (0x.. hex, decimal), names from symbols.txt, [x] (the u32 at x), + - *, ( ).
internal sealed class Expr
{
    readonly Game _g;
    readonly Symbols _s;
    string _t = "";
    int _i;
    int _depth;

    public Expr(Game g, Symbols s) { _g = g; _s = s; }

    public uint Eval(string text)
    {
        var (savedT, savedI) = (_t, _i);
        if (++_depth > 32)
            throw new FormatException("symbols nest too deep");
        try
        {
            _t = text;
            _i = 0;
            uint v = Sum();
            Skip();
            if (_i != _t.Length)
                throw new FormatException($"unexpected '{_t[_i..]}' in '{text}'");
            return v;
        }
        finally { (_t, _i) = (savedT, savedI); _depth--; }
    }

    void Skip() { while (_i < _t.Length && char.IsWhiteSpace(_t[_i])) _i++; }
    uint Sum()
    {
        uint v = Product();
        for (; ; )
        {
            Skip();
            if (_i < _t.Length && _t[_i] == '+') { _i++; v += Product(); }
            else if (_i < _t.Length && _t[_i] == '-') { _i++; v -= Product(); }
            else return v;
        }
    }
    uint Product()
    {
        uint v = Atom();
        Skip();
        while (_i < _t.Length && _t[_i] == '*') { _i++; v *= Atom(); Skip(); }
        return v;
    }
    uint Atom()
    {
        Skip();
        if (_i >= _t.Length)
            throw new FormatException("expression ends early");
        char c = _t[_i];
        if (c == '[')
        {
            _i++;
            uint a = Sum();
            Skip();
            if (_i >= _t.Length || _t[_i] != ']')
                throw new FormatException("missing ]");
            _i++;
            return _g.P(a);
        }
        if (c == '(')
        {
            _i++;
            uint a = Sum();
            Skip();
            if (_i >= _t.Length || _t[_i] != ')')
                throw new FormatException("missing )");
            _i++;
            return a;
        }
        int start = _i;
        while (_i < _t.Length && (char.IsLetterOrDigit(_t[_i]) || _t[_i] == '_' || _t[_i] == '.'))
            _i++;
        var word = _t[start.._i];
        if (word.Length == 0)
            throw new FormatException($"unexpected '{c}'");
        if (word.StartsWith("0x", StringComparison.OrdinalIgnoreCase))
            return uint.Parse(word[2..], NumberStyles.HexNumber);
        if (char.IsDigit(word[0]))
            return uint.Parse(word);
        if (_s.TryGet(word, out var sym))
            return Eval(sym.Expr);
        throw new FormatException($"unknown name '{word}'");
    }
}

internal sealed record Symbol(string Expr, string? Type);

internal sealed class Symbols
{
    readonly Dictionary<string, Symbol> _map = new(StringComparer.OrdinalIgnoreCase);
    public Symbols(string path)
    {
        if (!File.Exists(path))
            return;
        foreach (var raw in File.ReadAllLines(path))
        {
            var line = raw.Trim();
            int hash = line.IndexOf('#');
            if (hash >= 0)
                line = line[..hash].Trim();
            int eq = line.IndexOf('=');
            if (eq <= 0)
                continue;
            var name = line[..eq].Trim();
            var rest = line[(eq + 1)..].Trim();
            string? type = null;
            var parts = rest.Split(' ', StringSplitOptions.RemoveEmptyEntries);
            if (parts.Length > 1 && Program.Types.Contains(parts[^1]))
            {
                type = parts[^1];
                rest = string.Join(' ', parts[..^1]);
            }
            _map[name] = new Symbol(rest, type);
        }
    }
    public bool TryGet(string name, out Symbol s) => _map.TryGetValue(name, out s!);
    public IEnumerable<KeyValuePair<string, Symbol>> All => _map;
}

internal static class Program
{
    public static readonly HashSet<string> Types = new(StringComparer.OrdinalIgnoreCase) { "u8", "u16", "i16", "i32", "u32", "f32", "ptr" };
    public static string CoopRoot = Environment.GetEnvironmentVariable("RE0_COOP_ROOT") is { Length: > 0 } r ? r : @"F:\re0-coop";
    static Symbols _syms = null!;

    public static bool UnderCoopRoot(string path)
    {
        if (string.IsNullOrEmpty(path))
            return false;
        var root = System.IO.Path.GetFullPath(CoopRoot).TrimEnd('\\') + "\\";
        return System.IO.Path.GetFullPath(path).StartsWith(root, StringComparison.OrdinalIgnoreCase);
    }

    static int FindPid(string target)
    {
        if (int.TryParse(target, out int pid))
            return pid;
        var dir = System.IO.Path.Combine(CoopRoot, target);
        var want = System.IO.Path.GetFullPath(System.IO.Path.Combine(dir, "re0hd.exe"));
        foreach (var p in Process.GetProcessesByName("re0hd"))
            if (string.Equals(Game.ImagePath(p.Id), want, StringComparison.OrdinalIgnoreCase))
                return p.Id;
        throw new InvalidOperationException($"no re0hd.exe running from {dir}");
    }

    static Game Open(string target, bool write) => new(FindPid(target), target, write);

    static int Main(string[] args)
    {
        _syms = new Symbols(System.IO.Path.Combine(AppContext.BaseDirectory, "symbols.txt"));
        string? target = null;
        bool write = false;
        double timeout = 0;
        var rest = new List<string>();
        for (int i = 0; i < args.Length; i++)
        {
            if (args[i] == "-p" && i + 1 < args.Length) target = args[++i];
            else if (args[i] == "--write") write = true;
            else if (args[i] == "-t" && i + 1 < args.Length) timeout = double.Parse(args[++i], CultureInfo.InvariantCulture);
            else rest.Add(args[i]);
        }
        if (rest.Count == 0)
        {
            Console.WriteLine("usage: re0-inspect -p A|B|<pid> <command> [; <command>...]   (- reads commands from stdin)");
            Console.WriteLine("       re0-inspect diff A B <view | expr len>");
            Console.WriteLine("commands: read <expr> [len] | u8/u16/i16/i32/u32/f32/ptr <expr> | <symbol> | players | enemies | threads |");
            Console.WriteLine("          flags [id|from-to] | bag | title | save | phase | event | area | ui | coop | all | syms | watch <expr|symbol> [ms] [type] |");
            Console.WriteLine("          write <expr> <hex bytes> | setflag <id> <0|1>   (writes need --write and a game under the co-op root)");
            return 1;
        }
        try
        {
            if (rest[0] == "diff")
                return Diff(rest.Skip(1).ToList());
            using var g = Open(target ?? "A", write);
            var ex = new Expr(g, _syms);
            if (rest.Count == 1 && rest[0] == "-")
            {
                string? line;
                while ((line = Console.ReadLine()) != null)
                {
                    if (line.Trim().Length == 0) continue;
                    RunSafe(g, ex, Split(line), timeout);
                    Console.WriteLine(".");
                    Console.Out.Flush();
                }
                return 0;
            }
            var cmd = new List<string>();
            // An argument with spaces is split too, so "phase ; event" in one argument is two commands.
            foreach (var a in rest.SelectMany(a => a.Contains(' ') ? Split(a) : [a]).Append(";"))
            {
                if (a == ";") { if (cmd.Count > 0) RunSafe(g, ex, cmd, timeout); cmd = []; }
                else cmd.Add(a);
            }
            return 0;
        }
        catch (Exception e)
        {
            Console.WriteLine($"error: {e.Message}");
            return 2;
        }
    }

    static List<string> Split(string line)
    {
        // Brackets keep their spaces: "i32 [[0xDCBF3C] + 0x2C]+0x1030".
        var list = new List<string>();
        var sb = new StringBuilder();
        int depth = 0;
        foreach (char c in line)
        {
            if (c == '[' || c == '(') depth++;
            if (c == ']' || c == ')') depth--;
            if (char.IsWhiteSpace(c) && depth == 0) { if (sb.Length > 0) { list.Add(sb.ToString()); sb.Clear(); } }
            else sb.Append(c);
        }
        if (sb.Length > 0) list.Add(sb.ToString());
        return list;
    }

    static void RunSafe(Game g, Expr ex, List<string> cmd, double timeout)
    {
        try { foreach (var l in Run(g, ex, cmd, timeout)) Console.WriteLine(l); }
        catch (Exception e) { Console.WriteLine($"error: {e.Message}"); }
    }

    static string Value(Game g, uint a, string type) => type.ToLowerInvariant() switch
    {
        "u8" => g.U8(a).ToString(),
        "u16" => $"{g.U16(a)} (0x{g.U16(a):X4})",
        "i16" => ((short)g.U16(a)).ToString(),
        "i32" => g.I32(a).ToString(),
        "u32" => $"{g.U32(a)} (0x{g.U32(a):X8})",
        "f32" => g.F32(a).ToString("0.###", CultureInfo.InvariantCulture),
        "ptr" => $"0x{g.U32(a):X8}",
        _ => throw new FormatException($"unknown type {type}"),
    };

    static IEnumerable<string> Run(Game g, Expr ex, List<string> c, double timeout)
    {
        string op = c[0].ToLowerInvariant();
        string arg(int i) => i < c.Count ? c[i] : throw new FormatException($"{op}: missing argument {i}");
        switch (op)
        {
            case "read":
            {
                uint a = ex.Eval(arg(1));
                int len = c.Count > 2 ? (int)ex.Eval(c[2]) : 0x40;
                var b = g.Read(a, len);
                for (int o = 0; o < len; o += 16)
                {
                    var row = b.Skip(o).Take(16).ToArray();
                    yield return $"{a + o:X8}  {string.Join(' ', row.Select(x => x.ToString("X2"))),-47}  {new string(row.Select(x => x is >= 32 and < 127 ? (char)x : '.').ToArray())}";
                }
                yield break;
            }
            case "u8" or "u16" or "i16" or "i32" or "u32" or "f32" or "ptr":
                yield return Value(g, ex.Eval(arg(1)), op);
                yield break;
            case "players": foreach (var l in Players(g)) yield return l; yield break;
            case "enemies": foreach (var l in Enemies(g)) yield return l; yield break;
            case "weapons": foreach (var l in Weapons(g)) yield return l; yield break;
            case "objects": foreach (var l in Objects(g)) yield return l; yield break;
            case "units": foreach (var l in Objects(g, true)) yield return l; yield break;
            case "refs": foreach (var l in Refs(g)) yield return l; yield break;
            case "fight": foreach (var l in Views["fight"](g)) yield return l; yield break;
            case "threads": foreach (var l in Threads(g)) yield return l; yield break;
            case "flags": foreach (var l in Flags(g, c.Count > 1 ? c[1] : null)) yield return l; yield break;
            case "bag": foreach (var l in Bags(g)) yield return l; yield break;
            case "outfits": foreach (var l in Outfits(g)) yield return l; yield break;
            case "title": yield return Title(g); yield break;
            case "save": yield return SaveScreen(g); yield break;
            case "phase": yield return Phase(g); yield break;
            case "event": yield return Event(g); yield break;
            case "area": yield return $"area {AreaName(g)}"; yield break;
            case "ui": yield return Ui(g); yield break;
            case "coop": yield return Coop(g); yield break;
            case "camera": yield return Camera(g); yield break;
            case "all" or "where":
                yield return $"{AreaName(g)} | {Phase(g)} | {Event(g)} | {Ui(g)}";
                if (AreaName(g) == "title") yield return Title(g);
                yield return Coop(g);
                yield break;
            case "syms":
                foreach (var kv in _syms.All) yield return $"{kv.Key} = {kv.Value.Expr}{(kv.Value.Type != null ? " " + kv.Value.Type : "")}";
                yield break;
            case "watch":
            {
                string what = arg(1);
                int ms = c.Count > 2 ? int.Parse(c[2]) : 100;
                string type = c.Count > 3 ? c[3] : (_syms.TryGet(what, out var s) && s.Type != null ? s.Type : "i32");
                string? last = null;
                var sw = Stopwatch.StartNew();
                while (timeout <= 0 || sw.Elapsed.TotalSeconds < timeout)
                {
                    string v;
                    try { v = Views.TryGetValue(what, out var view) ? string.Join(" / ", view(g)) : Value(g, ex.Eval(_syms.TryGet(what, out var s2) ? s2.Expr : what), type); }
                    catch (Exception e) { v = "error: " + e.Message; }
                    if (v != last) { Console.WriteLine($"{sw.Elapsed.TotalSeconds,8:0.000}  {v}"); Console.Out.Flush(); last = v; }
                    Thread.Sleep(ms);
                }
                yield break;
            }
            case "dump":
            {
                // dump <expr> <len> <file>: raw bytes to a file (the exe's code is only readable decrypted in memory).
                uint a = ex.Eval(arg(1));
                int len = (int)ex.Eval(arg(2));
                var buf = new byte[len];
                for (int o = 0; o < len; o += 0x10000)
                {
                    int n = Math.Min(0x10000, len - o);
                    byte[]? part = g.TryRead(a + (uint)o, n);
                    if (part != null) Array.Copy(part, 0, buf, o, n);
                }
                File.WriteAllBytes(arg(3), buf);
                yield return $"dumped 0x{len:X} bytes from 0x{a:X8} to {arg(3)}";
                yield break;
            }
            case "sample":
            {
                // Every line of a view every <ms>, each prefixed with the wall clock in ms (UTC, precise): two
                // samplers on two games line up by time (co-op drift between an owner and its puppets).
                string what = arg(1);
                int ms = c.Count > 2 ? int.Parse(c[2]) : 33;
                if (!Views.TryGetValue(what, out var view)) throw new FormatException($"sample: unknown view {what}");
                var sw = Stopwatch.StartNew();
                while (timeout <= 0 || sw.Elapsed.TotalSeconds < timeout)
                {
                    long now = DateTime.UtcNow.Ticks / 10000;
                    try { foreach (var l in view(g)) Console.WriteLine($"{now} {l}"); }
                    catch (Exception e) { Console.WriteLine($"{now} error: {e.Message}"); }
                    Console.Out.Flush();
                    Thread.Sleep(ms);
                }
                yield break;
            }
            case "write":
            {
                uint a = ex.Eval(arg(1));
                var bytes = string.Concat(c.Skip(2)).Replace(" ", "");
                var data = Convert.FromHexString(bytes);
                g.Write(a, data);
                yield return $"wrote {data.Length} byte(s) at 0x{a:X8}";
                yield break;
            }
            case "setflag":
            {
                int id = (int)ex.Eval(arg(1));
                bool on = ex.Eval(arg(2)) != 0;
                uint a = ex.Eval("flags") + (uint)(id / 32) * 4;
                uint w = g.U32(a);
                w = on ? w | (1u << (id % 32)) : w & ~(1u << (id % 32));
                g.Write(a, BitConverter.GetBytes(w));
                yield return $"flag {id} = {(on ? 1 : 0)} (raw bit write, no side effects)";
                yield break;
            }
            default:
                if (_syms.TryGet(c[0], out var sym))
                {
                    uint a = ex.Eval(sym.Expr);
                    yield return sym.Type != null ? $"{c[0]} = {Value(g, a, sym.Type)}" : $"{c[0]} = 0x{a:X8}";
                    yield break;
                }
                throw new FormatException($"unknown command '{c[0]}'");
        }
    }

    static readonly Dictionary<string, Func<Game, IEnumerable<string>>> Views = new(StringComparer.OrdinalIgnoreCase)
    {
        ["players"] = Players,
        ["enemies"] = Enemies,
        ["weapons"] = Weapons,
        ["objects"] = Objects,
        ["units"] = g => Objects(g, true),
        ["refs"] = Refs,
        ["threads"] = Threads,
        ["flags"] = g => Flags(g, null),
        ["bag"] = Bags,
        ["title"] = g => [Title(g)],
        ["phase"] = g => [Phase(g)],
        ["event"] = g => [Event(g)],
        ["ui"] = g => [Ui(g)],
        ["coop"] = g => [Coop(g)],
        ["area"] = g => [AreaName(g)],
        // The shared countdown (script manager +0x2C, ticks at 30/s, -1 stopped), round-trip precision: `sample timer 2` on both
        // games lines the two timers up by wall clock (the guest's timer against the host's, a frame is 0.5 tick).
        ["timer"] = g => { uint sm = g.P(0xDCBEBC); return [sm != 0 ? $"timer {g.F32(sm + 0x2C):R}" : "timer none"]; },
        // Players (with the last hit's group/index +0x69C4/+0x69C8 and the grab phase +0x69CC) and enemies: what a fight did.
        ["fight"] = g => Players(g).Select(l => l.StartsWith("controlled") || l.StartsWith("partner") ? l + PlayerDamage(g, l.StartsWith("controlled") ? 0x2Cu : 0x3Cu) : l).Concat(Enemies(g)),
    };
    static string PlayerDamage(Game g, uint off)
    {
        uint sp = g.P(0xDCBF3C), u = sp != 0 ? g.P(sp + off) : 0;
        return u == 0 ? "" : $" dmg {g.I32(u + 0x69C4)}/{g.I32(u + 0x69C8)} grab {g.I32(u + 0x69CC)} cond {g.I32(u + 0x68BC)} attacker 0x{g.U32(u + 0x68FC):X8} yaw {2 * Math.Atan2(g.F32(u + 0x54), g.F32(u + 0x5C)) * 180 / Math.PI:0}";
    }

    // --- Views ---------------------------------------------------------------------------------------

    static readonly Dictionary<uint, string> AreaVt = new()
    {
        [0xCB5D20] = "startup", [0xCB5BC4] = "logo", [0xCB5DA0] = "title", [0xCB5A68] = "ingamestart", [0xCB5968] = "game",
        [0xCB5C54] = "result", [0xCB58D0] = "credit", [0xCB5CCC] = "staffroll", [0xCB5AB8] = "leech-startup", [0xCB5B14] = "leech-title",
    };

    static (string name, uint obj) Area(Game g)
    {
        uint sArea = g.P(0xE2D8C0);
        if (sArea == 0) return ("none", 0);
        uint depth = g.U32Or(sArea + 0x3824, 0);
        if (depth == 0 || depth > 8) return ("none", 0);
        for (int i = (int)depth - 1; i >= 0; i--)
        {
            uint a = g.P(sArea + 0x382C + (uint)i * 4);
            if (a != 0 && AreaVt.TryGetValue(g.P(a), out var n)) return (n, a);
        }
        return ($"other(depth {depth})", 0);
    }
    static string AreaName(Game g) => Area(g).name;

    static readonly string[] PhaseNames = ["0", "main", "2", "3", "door", "sub-screen", "6", "up-cut", "8", "change", "event-demo", "map", "movie", "event", "dead", "15", "staffroll", "results"];

    static string Phase(Game g)
    {
        uint rc = g.P(0xDCBEB4);
        if (rc == 0) return "phase -";
        int ph = g.I32Or(rc + 0xCC, -1), pend = g.I32Or(rc + 0xD0, -1);
        string pn = ph >= 0 && ph < PhaseNames.Length ? PhaseNames[ph] : ph.ToString();
        uint scene = g.P(g.P(0xDCBF40) + 0x20);
        int room = scene != 0 ? g.I32Or(scene + 0x0C, -1) : -1;
        uint state = g.P(0xDCBE9C) is var gs and not 0 ? g.U32Or(gs + 0x50, 0) : 0;
        // The phase stack (+0xD4, depth +0xF4) and sGameUnit's pause-mode mask (+0x33D8D0; 7 and 8 = a menu's pause).
        int depth = g.I32Or(rc + 0xF4, 0);
        var stack = new List<string>();
        for (int i = 0; i < depth && i < 8; i++) stack.Add(g.I32Or(rc + 0xD4 + (uint)i * 4, -1).ToString(CultureInfo.InvariantCulture));
        uint gu = g.P(0xE2D434);
        uint mask = gu != 0 ? g.U32Or(gu + 0x33D8D0, 0) : 0;
        return $"room {RoomName(room)} phase {ph} {pn}{(pend >= 0 ? $" (pending {pend})" : "")} state 0x{state:X} stack [{string.Join(',', stack)}] pause 0x{mask:X}";
    }

    // The camera: the current scene's cut (SceneInfo +0x10), the cut shown (sScrManager +0x1E8), a cut asked for
    // (sRoomControl +0x30, -1 none: the main phase changes to it next frame) and whose place picks the cut (sGameInfo +0x58:
    // 0 the controlled character, 1 the partner, 2 a script's camera).
    static string Camera(Game g)
    {
        uint scene = g.P(g.P(0xDCBF40) + 0x20);
        uint scr = g.P(0xDCF344), rc = g.P(0xDCBEB4), gi = g.P(0xDCBE9C);
        int room = scene != 0 ? g.I32Or(scene + 0x0C, -1) : -1;
        // sRoomControl +0x60: the character change's filter (uCharaChangeFilter: +0x54 state, +0x40 alpha, +0x4C timer).
        uint filter = rc != 0 ? g.P(rc + 0x60) : 0;
        string f = filter != 0
            ? string.Format(CultureInfo.InvariantCulture, " filter {0} alpha {1:0.00} timer {2:0.0}", g.I32Or(filter + 0x54, -9), g.F32Or(filter + 0x40, -9), g.F32Or(filter + 0x4C, -9))
            : " filter -";
        return string.Format(CultureInfo.InvariantCulture, "camera room {0} cut {1} shown {2} asked {3} target {4}{5}", RoomName(room),
            scene != 0 ? g.I32Or(scene + 0x10, -9) : -9, scr != 0 ? g.I32Or(scr + 0x1E8, -9) : -9, rc != 0 ? g.I32Or(rc + 0x30, -9) : -9,
            gi != 0 ? g.I32Or(gi + 0x58, -9) : -9, f);
    }

    static string RoomName(int room)
    {
        if (room < 0) return "-";
        // The loader's FormatRoomCode: stage letters from the stage table aren't readable here; the id is
        // what the bot shows as RoomId. Train rooms (stage 0) are tr00..; other stages print the raw id.
        return room < 0x30 ? $"tr{room:x2}({room})" : $"{room}";
    }

    static string Event(Game g)
    {
        uint ed = g.P(0xDCBE98);
        uint edFlags = ed != 0 ? g.U32Or(ed + 0x38, 0) : 0;
        uint rc = g.P(0xDCBEB4);
        int ph = rc != 0 ? g.I32Or(rc + 0xCC, -1) : -1;
        string what = ph switch { 10 => "event demo", 12 => "movie", 13 => "event", _ => "no event phase" };
        uint gs = g.P(0xDCBE9C);
        return $"event: {what} | eventdemo flags 0x{edFlags:X}{((edFlags & 8) != 0 ? " skippable" : "")} | skip 0x{(gs != 0 ? g.U32Or(gs + 0x54, 0) : 0):X}";
    }

    static string Ui(Game g)
    {
        uint m = g.P(g.P(0xE2DAA4) + 0x3B0);
        string msg = m == 0 ? "msg -" : $"msg vis {g.U8(m + 0x2AC)} phase {g.I32(m + 0x284)} choice {(g.U8(m + 0x27C) != 0 ? $"{g.I32(m + 0x2A0)}/{g.I32(m + 0x298)}" : "-")}";
        uint sm = g.P(0xDCEBD0);
        return $"{msg} | submenu {(sm != 0 ? g.I32Or(sm + 0x2C, -1) : -1)}";
    }

    // The title screen object (vtable 0xCE2A08, update +0x20 = 0x5EBAD0: a switch on its state +0x27C;
    // the main menu's cursor is +0x288 (state 0x20: 0 Load Game, 1 New Game, 2 Options, 3 Extras), the
    // difficulty pick's +0x2A0 (state 0x22: 0 Easy, 1 Normal, 2 Hard; confirmed -> state 0x2E, Game Setup).
    // Found by a heap scan, cached per process in %TEMP%.
    const uint TitleVtable = 0xCE2A08;
    static uint TitleObject(Game g)
    {
        var cache = System.IO.Path.Combine(System.IO.Path.GetTempPath(), $"re0-inspect-{g.Pid}-title.txt");
        if (File.Exists(cache) && uint.TryParse(File.ReadAllText(cache), NumberStyles.HexNumber, null, out uint c) && g.U32Or(c, 0) == TitleVtable)
            return c;
        var all = g.FindByVtable(TitleVtable, a => g.I32Or(a + 0x27C, -1) is >= 0 and < 0x60, 1);
        if (all.Count == 0) return 0;
        File.WriteAllText(cache, all[0].ToString("X"));
        return all[0];
    }

    // The save screen (uGUISave, vtable 0xCE07E0, update 0x5D2A70: a page by mode +0x3E8, step +0x3EC). The list
    // (mode 4, 0x5D42B0): the selected slot +0x3D0 (0..19; Down after 19 wraps to 0), its row on screen +0x3D4
    // (0..5). sSaveManager (*0xDCC018): the save point +0x28, the save op (cSaveManager +0x20: op +0x04, step +0x08,
    // result +0x0C, slot +0x10). Not cached: a new screen each time.
    static string SaveScreen(Game g)
    {
        uint sm = g.P(0xDCC018), cm = sm != 0 ? g.P(sm + 0x20) : 0;
        string mgr = cm == 0 ? "no save manager" : $"save point 0x{g.U8(sm + 0x28):X} op {g.I32(cm + 4)} step {g.I32(cm + 8)} result {g.I32(cm + 0xC)} slot {g.I32(cm + 0x10)}";
        var all = g.FindByVtable(0xCE07E0, a => g.I32Or(a + 0x3E8, -1) is >= 1 and <= 11, 1);
        if (all.Count == 0) return $"save: no save screen | {mgr}";
        uint o = all[0];
        return $"save screen mode {g.I32(o + 0x3E8)} step {g.I32(o + 0x3EC)} slot {g.I32(o + 0x3D0) + 1} row {g.I32(o + 0x3D4)} (object 0x{o:X8}) | {mgr}";
    }

    static string Title(Game g)
    {
        var name = AreaName(g);
        if (name != "title") return $"title: not on the title ({name})";
        uint obj = TitleObject(g);
        if (obj == 0) return "title: no title object found";
        return $"title state 0x{g.I32(obj + 0x27C):X} menu {g.I32(obj + 0x288)} cursor {g.I32(obj + 0x2A0)} difficulty {g.I32Or(g.P(0xDCBE9C) + 0x34, -1)} mode {g.I32Or(g.P(0xDCBE9C) + 0x74, -1)} (object 0x{obj:X8})";
    }

    static IEnumerable<string> Players(Game g)
    {
        uint sp = g.P(0xDCBF3C);
        if (sp == 0) { yield return "players: no sPlayer"; yield break; }
        yield return $"team {g.U8(sp + 0x40)}";
        foreach (var (label, off) in new[] { ("controlled", 0x2Cu), ("partner", 0x3Cu) })
        {
            uint u = g.P(sp + off);
            if (u == 0) { yield return $"{label}: none"; continue; }
            uint vt = g.P(u);
            string who = vt switch { 0xCCFD10 or 0xCCF900 => "Rebecca", 0xCCF5A0 or 0xCCFA50 => "Billy", _ => $"vt {vt:X}" };
            uint scene = g.P(u + 0xFF4);
            int room = scene != 0 ? g.I32Or(scene + 0x0C, -1) : -1;
            uint think = g.P(u + 0x67B8);
            string th = think != 0 ? $"{g.I32Or(think + 8, -1)}/{g.I32Or(think + 0xC, -1)}/{g.I32Or(think + 0x10, -1)}" : "-";
            yield return string.Format(CultureInfo.InvariantCulture,
                "{0,-10} {1,-7} room {2,-9} pos ({3:0},{4:0},{5:0}) hp {6} motion 0x{7:X4} f {8:0.0} think {9} held 0x{10:X} weapon {11} coll 0x{12:X} flags 0x{13:X} unit 0x{14:X8}",
                label, who, RoomName(room), g.F32(u + 0x40), g.F32(u + 0x44), g.F32(u + 0x48), g.I32(u + 0x1030), g.U16(u + 0x4A4),
                g.F32(u + 0x4EC), th, g.U32(u + 0x6A00), g.U32(u + 0x6950), g.U32(u + 0x16EC), g.U32(u + 0x68C4), u);
        }
    }

    // The players' weapons in the hand and their effects, and sGameChara's weapon resources (chara type 0x74): what
    // decides whether the lit molotov shows (wiki Co-op, "The molotov's flame"). The weapon unit is uPlayerBase +0x6838,
    // its effect provider +0x6790 (an rEffectProvider; +0x50 bit 0x1 loaded); the flame's sGameEffect handle +0x6A38
    // (id, slot): live when sGameEffect (*0xE2DA7C) slot's entry (+0x3F4 + slot * 0x24) has the id at +0xC and an
    // effect unit at +4 whose state (+0xC & 7) is 1 or 2 (getPointer 0x55DE00).
    static IEnumerable<string> Weapons(Game g)
    {
        uint sp = g.P(0xDCBF3C), fx = g.P(0xE2DA7C);
        if (sp == 0) { yield return "weapons: no sPlayer"; yield break; }
        foreach (var (label, off) in new[] { ("controlled", 0x2Cu), ("partner", 0x3Cu) })
        {
            uint u = g.P(sp + off);
            if (u == 0) { yield return $"{label}: none"; continue; }
            uint w = g.P(u + 0x6838), prov = w != 0 ? g.P(w + 0x6790) : 0;
            uint id = g.U32(u + 0x6A38), slot = g.U32(u + 0x6A3C);
            string fire = "none";
            if (id != g.U32(0xD963CC) || slot != g.U32(0xD963D0))
            {
                bool live = false;
                if (fx != 0 && slot < 0x80)
                {
                    uint e = fx + 0x3F4 + slot * 0x24, unit = g.P(e + 4);
                    live = g.U32Or(e + 0xC, 0) == id && unit != 0 && (g.U32Or(unit + 0xC, 0) & 7) is 1 or 2;
                }
                fire = $"0x{id:X}/{slot} {(live ? "live" : "dead")}";
            }
            yield return $"{label,-10} weapon {g.U32(u + 0x6950),2} unit 0x{w:X8} provider 0x{prov:X8}{(prov != 0 ? ((g.U32Or(prov + 0x50, 0) & 1) != 0 ? " loaded" : " not loaded") : "")} fire {fire}";
        }
        uint gc = g.P(0xDCC0D0);
        if (gc == 0) yield break;
        var res = new List<string>();
        void Walk(uint n, uint head, int depth)
        {
            if (n == 0 || n == head || depth > 64 || g.U8(n + 0xD) != 0) return;
            Walk(g.P(n), head, depth + 1);
            if (g.I32(n + 0x10) == 0x74)
            {
                uint r = g.P(n + 0x18), m = r != 0 ? g.P(r + 0x630) : 0, p = r != 0 ? g.P(r + 0x1290) : 0;
                string St(uint a) => a == 0 ? "-" : (g.U32Or(a + 0x50, 0) & 1) != 0 ? "loaded" : "loading";
                res.Add($"(0x74, {g.U32(n + 0x14)}) 0x{r:X8} model {St(m)} provider {St(p)}");
            }
            Walk(g.P(n + 8), head, depth + 1);
        }
        uint headNode = g.P(gc + 0x5C0);
        if (headNode != 0) Walk(g.P(headNode + 4), headNode, 0);
        yield return "weapon resources: " + (res.Count == 0 ? "none" : string.Join("; ", res));
    }

    // The players' outfits: each character's selected one (sPlayerCostume *0xDCC00C: the current entry of Rebecca at +0x54,
    // Billy's at +0x60, the id its first byte) and, for each player unit, the chara resource that owns its model (sGameChara's
    // resource map, the resource's model at +0x630 is the unit's +0xF0) with the outfit that resource was made for (its sub
    // type +0x1AE0, bits 16..23: what cCharaResourcePlayerBase::getCostumeID 0x50DD10 reads).
    static IEnumerable<string> Outfits(Game g)
    {
        uint pc = g.P(0xDCC00C), sp = g.P(0xDCBF3C), gc = g.P(0xDCC0D0);
        yield return pc == 0 ? "outfits: no sPlayerCostume" : $"selected: Rebecca {g.U8(pc + 0x54)} Billy {g.U8(pc + 0x60)}";
        if (sp == 0 || gc == 0) yield break;
        var byModel = new Dictionary<uint, (int type, uint id, uint res)>();
        void Walk(uint n, uint head, int depth)
        {
            if (n == 0 || n == head || depth > 64 || g.U8(n + 0xD) != 0) return;
            Walk(g.P(n), head, depth + 1);
            uint r = g.P(n + 0x18), m = r != 0 ? g.P(r + 0x630) : 0;
            if (m != 0) byModel[m] = (g.I32(n + 0x10), g.U32(n + 0x14), r);
            Walk(g.P(n + 8), head, depth + 1);
        }
        uint headNode = g.P(gc + 0x5C0);
        if (headNode != 0) Walk(g.P(headNode + 4), headNode, 0);
        foreach (var (label, off) in new[] { ("controlled", 0x2Cu), ("partner", 0x3Cu) })
        {
            uint u = g.P(sp + off);
            if (u == 0) { yield return $"{label}: none"; continue; }
            uint model = g.P(u + 0xF0);
            yield return byModel.TryGetValue(model, out var e)
                ? $"{label,-10} model 0x{model:X8} resource (0x{e.type:X}, {e.id}) 0x{e.res:X8} outfit {(g.U32(e.res + 0x1AE0) >> 16) & 0xFF}"
                : $"{label,-10} model 0x{model:X8} resource not found";
        }
    }
    // The enemy children made without an arrange slot, by vtable: the small bat, Marcus's leech, body and pieces, the
    // Centurion's captive Rebecca (uEnemy3bRebecca, a player-type unit).
    static uint ChildType(uint vtable) => vtable switch { 0xCC0458 => 0x35, 0xCC1E60 => 0x41, 0xCC2B38 => 0x44, 0xCC2F70 => 0x45, 0xCC1618 => 0x3B, _ => 0 };

    static IEnumerable<string> Enemies(Game g)
    {
        uint gc = g.P(0xDCC0D0), arr = g.P(0xDCC010), sp = g.P(0xDCBF3C);
        uint p0 = sp != 0 ? g.P(sp + 0x2C) : 0, p1 = sp != 0 ? g.P(sp + 0x3C) : 0;
        if (gc == 0) { yield return "enemies: no sGameChara"; yield break; }
        int n = 0;
        for (uint i = 0; i < 0x5A; i++)
        {
            uint u = g.P(gc + 0x2C + i * 0x10);
            if (u == 0 || u == p0 || u == p1) continue;
            int slot = g.I32Or(u + 0xFF0, -1);
            uint type = arr != 0 && slot >= 0 && slot < 0x4E8 ? g.U32Or(arr + 0x28 + (uint)slot * 0x5C + 0x0C, 0) : 0;
            if (type == 0 && g.P(u) == 0xCC7CE0) continue; // floor items
            if (type == 0) type = ChildType(g.P(u)); // children (no arrange slot): by their vtable
            uint scene = g.P(u + 0xFF4);
            int room = scene != 0 ? g.I32Or(scene + 0x0C, -1) : -1;
            // After the unit: the arrange slot (the co-op net id, the same on both PCs), the yaw in degrees from
            // the quaternion (+0x50: 2 atan2(qy, qw)), the attr words +0x6840..+0x684C and the collision bits.
            double yaw = 2 * Math.Atan2(g.F32(u + 0x54), g.F32(u + 0x5C)) * 180 / Math.PI;
            yield return string.Format(CultureInfo.InvariantCulture,
                "#{0,-2} type 0x{1:X2} room {2,-9} routine {3}/{4}/{5} state {6} hp {7,4} pos ({8:0},{9:0},{10:0}) motion 0x{11:X4} f {12:0.0} unit 0x{13:X8} slot {14} yaw {15:0} attr {16:X}/{17:X}/{18:X}/{19:X} coll 0x{20:X}",
                i, type, RoomName(room), g.I32(u + 0x67A4), g.I32(u + 0x67A8), g.I32(u + 0x67AC), g.I32(u + 0x6A0C), g.I32(u + 0x1030),
                g.F32(u + 0x40), g.F32(u + 0x44), g.F32(u + 0x48), g.U16(u + 0x4A4), g.F32(u + 0x4EC), u, slot, yaw,
                g.U32(u + 0x6840), g.U32(u + 0x6844), g.U32(u + 0x6848), g.U32(u + 0x684C), g.U32(u + 0x16EC));
            n++;
        }
        if (n == 0) yield return "enemies: none";
    }

    // The room objects (arrange type 112: doors, lifts, busts) with a unit: arrange id (node +0x10), slot, position,
    // yaw (from the quaternion at +0x50), the hide reasons (+0xFC8; 0x2 a script's ObjInvisibleType) and whether it is
    // drawn (+0x0C bit 0x4000). Open items day (16 Dec 2026): what the other player's action moved.
    // Room objects (type 112); all: every unit in sGameChara with its type (items, effects, ...).
    static IEnumerable<string> Objects(Game g) => Objects(g, false);

    static IEnumerable<string> Objects(Game g, bool all)
    {
        uint gc = g.P(0xDCC0D0), arr = g.P(0xDCC010);
        if (gc == 0 || arr == 0) { yield return "objects: no sGameChara"; yield break; }
        int n = 0;
        for (uint i = 0; i < 0x5A; i++)
        {
            uint u = g.P(gc + 0x2C + i * 0x10);
            if (u == 0) continue;
            int slot = g.I32Or(u + 0xFF0, -1);
            if (slot < 0 || slot >= 0x4E8) continue;
            uint node = arr + 0x28 + (uint)slot * 0x5C;
            uint type = g.U32Or(node + 0x0C, 0);
            if (!all && type != 112) continue;
            double yaw = 2 * Math.Atan2(g.F32(u + 0x54), g.F32(u + 0x5C)) * 180 / Math.PI;
            yield return string.Format(CultureInfo.InvariantCulture, (all ? $"type {type} " : "") + "obj {0} slot {1} pos ({2:0.0},{3:0.0},{4:0.0}) yaw {5:0.0} hide 0x{6:X} drawn {7}",
                g.U32(node + 0x10), slot, g.F32(u + 0x40), g.F32(u + 0x44), g.F32(u + 0x48), yaw, g.U32(u + 0xFC8), (g.U32(u + 0x0C) & 0x4000) != 0 ? 1 : 0);
            n++;
        }
        if (n == 0) yield return "objects: none";
    }

    // Each enemy's fields (unit +0..+0x7000, dword-aligned) that hold a player unit: C = the controlled unit
    // (sPlayer+0x2C), P = the partner (+0x3C). What a takeover must leave pointing at real units (Dec 2026).
    static IEnumerable<string> Refs(Game g)
    {
        uint gc = g.P(0xDCC0D0), arr = g.P(0xDCC010), sp = g.P(0xDCBF3C);
        uint p0 = sp != 0 ? g.P(sp + 0x2C) : 0, p1 = sp != 0 ? g.P(sp + 0x3C) : 0;
        if (gc == 0) { yield return "refs: no sGameChara"; yield break; }
        for (uint i = 0; i < 0x5A; i++)
        {
            uint u = g.P(gc + 0x2C + i * 0x10);
            if (u == 0 || u == p0 || u == p1) continue;
            int slot = g.I32Or(u + 0xFF0, -1);
            uint type = arr != 0 && slot >= 0 && slot < 0x4E8 ? g.U32Or(arr + 0x28 + (uint)slot * 0x5C + 0x0C, 0) : 0;
            if (type < 0x10 || type > 0x6F) continue;
            byte[]? b = g.TryRead(u, 0x7000);
            if (b == null) continue;
            var hits = new List<string>();
            for (int o = 0x100; o + 4 <= b.Length; o += 4)
            {
                uint v = BitConverter.ToUInt32(b, o);
                if (v != 0 && (v == p0 || v == p1)) hits.Add($"+0x{o:X}={(v == p0 ? 'C' : 'P')}");
            }
            yield return $"#{i} slot {slot} type 0x{type:X2} hp {g.I32(u + 0x1030)} routine {g.I32(u + 0x67A4)}/{g.I32(u + 0x67A8)} unit 0x{u:X8}: {string.Join(' ', hits)}";
        }
    }

    static IEnumerable<string> Threads(Game g)
    {
        uint trig = g.P(0xDCBEBC);
        if (trig == 0) { yield return "threads: no sEventScript"; yield break; }
        int n = 0;
        for (uint i = 0; i < 8; i++)
        {
            uint t = trig + 0x114 + i * 0x88;
            uint script = g.U32Or(t + 0x08, 0);
            if (script == 0) continue;
            // +0x00 is the slot's active byte: a free slot keeps its last thread's room, script and pc (0x57F6F0
            // takes a slot with it 0), which looked like a thread still running at its last op.
            if (g.TryRead(t, 1) is not { } act || act[0] == 0) continue;
            int room = g.I32Or(t + 0x04, -1), pc = g.I32Or(t + 0x0C, -1), step = g.I32Or(t + 0x38, 0), depth = g.I32Or(t + 0x54, 0);
            short trg = (short)(g.U16(t + 0x34));
            // Ops are 16-bit big-endian; the first operand follows (EventProcWait 30 = 0x0093 0x001E).
            byte[]? b = pc >= 0 ? g.TryRead(script + (uint)pc, 4) : null;
            int opcode = b != null ? (b[0] << 8) | b[1] : -1, arg0 = b != null ? (b[2] << 8) | b[3] : -1;
            yield return $"thread {i} room {RoomName(room)} T{trg} pc 0x{pc:X} op 0x{opcode:X2} ({arg0}) step {(step == 0x7E570E5D ? "END-HOLD" : step.ToString())} depth {depth} script 0x{script:X8}";
            n++;
        }
        if (n == 0) yield return "threads: none running";
    }

    static IEnumerable<string> Flags(Game g, string? which)
    {
        uint f = g.P(0xDCC014);
        if (f == 0) { yield return "flags: no sFlagManager"; yield break; }
        var words = g.Read(f + 0x20, 0x47 * 4);
        bool Bit(int id) => (BitConverter.ToUInt32(words, id / 32 * 4) & (1u << (id % 32))) != 0;
        if (which != null)
        {
            var parts = which.Split('-');
            int from = ParseInt(parts[0]), to = parts.Length > 1 ? ParseInt(parts[1]) : from;
            var on = Enumerable.Range(from, to - from + 1).Where(Bit).ToList();
            yield return from == to ? $"flag {from} = {(Bit(from) ? 1 : 0)}" : $"flags {from}-{to} set: {string.Join(' ', on)}";
            yield break;
        }
        var set = Enumerable.Range(0, 0x47 * 32).Where(Bit).ToList();
        yield return $"{set.Count} flags set: {string.Join(' ', set)}";
    }

    static int ParseInt(string s) => s.StartsWith("0x", StringComparison.OrdinalIgnoreCase) ? int.Parse(s[2..], NumberStyles.HexNumber) : int.Parse(s);

    static IEnumerable<string> Bags(Game g)
    {
        uint it = g.P(0xDCBF44);
        if (it == 0) { yield return "bag: no sItem"; yield break; }
        for (uint c = 0; c < 2; c++)
        {
            uint bag = it + 0x20 + c * 0x40;
            var slots = Enumerable.Range(0, 6).Select(s => $"{g.I32(bag + 4 + (uint)s * 8)}x{g.I32(bag + 8 + (uint)s * 8)}");
            yield return $"{(c == 0 ? "Rebecca" : "Billy  ")} owner {g.I32(bag)} slots {string.Join(' ', slots)} personal {g.I32(bag + 0x34)}x{g.I32(bag + 0x38)} equipped {g.I32(bag + 0x3C)} byte {g.U8(it + 0xA0 + c)}";
        }
    }

    // The loader's EnhancedDebugState (coop/debug_state.h), exported by dinput8.dll.
    static readonly string[] NetStates = ["off", "listening", "connecting", "connected", "timed out"];
    static readonly string[] JoinStates = ["Idle", "WaitSave", "ToTitle", "Loading", "Synced"];
    // EnhancedDebugState +0x38 (M16): the inventory or map, and whether it pauses this PC.
    static readonly string[] MenuStates = ["-", "paused", "running", "closing"];
    static string Coop(Game g)
    {
        uint mod = g.ModuleBase("dinput8.dll");
        uint s = g.Export(mod, "EnhancedDebugState");
        if (s == 0) return "coop: no EnhancedDebugState export (an older loader, or no loader)";
        if (g.CStr(s, 8) != "ENDBG01") return $"coop: unexpected EnhancedDebugState at 0x{s:X8}";
        string Name(string[] names, int v) => v >= 0 && v < names.Length ? names[v] : v.ToString();
        int net = g.I32(s + 0x10), join = g.I32(s + 0x1C);
        // Version 2 (#176): Steam invites, the runtime session and the join freeze.
        string invite = "";
        if (g.U32(s + 0x08) >= 2)
            invite = string.Format(CultureInfo.InvariantCulture, " | invite {0} session {1} frozen {2} serial {3} lobby 0x{4:X16} lobbies {5} box {6}",
                Name(InviteStages, g.I32(s + 0xE0)), Name(RuntimeStates, g.I32(s + 0xE4)), g.I32(s + 0xE8), g.U32(s + 0xEC),
                (ulong)g.U32(s + 0xF0) | ((ulong)g.U32(s + 0xF4) << 32), Name(LobbyStates, g.I32(s + 0xF8)), g.I32(s + 0xFC));
        // Version 3 (16 Dec 2026): hold to swap and the spectating label, as the overlay draws them.
        string swap = "";
        if (g.U32(s + 0x08) >= 3)
            swap = string.Format(CultureInfo.InvariantCulture,
                " | label \"{0}\" alpha {1:0.00} | swap hold {2} stage {3} swaps {4} plays {5} refusal {6} | local \"{7}\" {8:0.00} | remote \"{9}\" {10:0.00}",
                g.CStr(s + 0x100, 48), g.F32(s + 0x130), Name(SwapHolds, g.I32(s + 0x134)), Name(SwapStages, g.I32(s + 0x138)), g.U32(s + 0x13C),
                Name(Characters, g.I32(s + 0x1AC)), g.I32(s + 0x1A8), g.CStr(s + 0x140, 48), g.F32(s + 0x170), g.CStr(s + 0x174, 48), g.F32(s + 0x1A4));
        // Version 4 (16 Dec 2026): what decided the label (1 session, 2 story roles spectate, 4 watch, 8 story on, 16 wanted, 32 flags spectate).
        if (g.U32(s + 0x08) >= 4)
            swap += string.Format(CultureInfo.InvariantCulture, " | label inputs 0x{0:X2}", g.I32(s + 0x1B0));
        // Version 5 (17 Dec 2026): spectating across rooms (spectate.h Away).
        if (g.U32(s + 0x08) >= 5)
            swap += string.Format(CultureInfo.InvariantCulture, " | away {0} room {1} called {2}", Name(AwayModes, g.I32(s + 0x1B4)),
                g.I32(s + 0x1B8), g.I32(s + 0x1BC));
        return CoopV1(g, s, net, join, Name) + invite + swap;
    }
    static readonly string[] SwapHolds = ["idle", "down", "requesting", "waiting", "spent"];
    static readonly string[] AwayModes = ["off", "camera", "follow", "return"];
    static readonly string[] SwapStages = ["idle", "host-asked", "guest-ready"];
    static readonly string[] Characters = ["-", "Rebecca", "Billy"];
    static readonly string[] InviteStages = ["idle", "entering", "asking", "connecting", "connected"];
    static readonly string[] RuntimeStates = ["none", "armed", "live"];
    static readonly string[] LobbyStates = ["off", "on", "open"];
    static string CoopV1(Game g, uint s, int net, int join, Func<string[], int, string> Name)
    {
        return string.Format(CultureInfo.InvariantCulture,
            "coop: frame {0} | net {1} (conn {2}, rtt {3:0} ms) | join {4} | story {5}{6} | barrier {7} kind {8} id {9} | new game {10} | menu {12} | enemy inbox {13} | status \"{11}\"",
            g.U32(s + 0x0C), Name(NetStates, net), g.U32(s + 0x14), g.F32(s + 0x18), Name(JoinStates, join), g.I32(s + 0x20) != 0 ? "on" : "off",
            g.I32(s + 0x24) != 0 ? " spectating" : "", g.I32(s + 0x28), g.I32(s + 0x2C), g.I32(s + 0x30), g.I32(s + 0x34), g.CStr(s + 0x40, 160),
            Name(MenuStates, g.I32(s + 0x38)), g.I32(s + 0x3C));
    }

    // --- diff ------------------------------------------------------------------------------------------

    static int Diff(List<string> a)
    {
        if (a.Count < 3) { Console.WriteLine("usage: diff A B <view | expr len>"); return 1; }
        using var ga = Open(a[0], false);
        using var gb = Open(a[1], false);
        if (Views.TryGetValue(a[2], out var view))
        {
            if (a[2].Equals("flags", StringComparison.OrdinalIgnoreCase))
            {
                var fa = FlagSet(ga); var fb = FlagSet(gb);
                Console.WriteLine($"only {a[0]}: {string.Join(' ', fa.Except(fb))}");
                Console.WriteLine($"only {a[1]}: {string.Join(' ', fb.Except(fa))}");
                return 0;
            }
            var la = view(ga).ToList(); var lb = view(gb).ToList();
            int same = 0;
            for (int i = 0; i < Math.Max(la.Count, lb.Count); i++)
            {
                string x = i < la.Count ? la[i] : "", y = i < lb.Count ? lb[i] : "";
                if (x == y) { same++; continue; }
                Console.WriteLine($"{a[0]}: {x}");
                Console.WriteLine($"{a[1]}: {y}");
            }
            Console.WriteLine($"({same} line(s) equal)");
            return 0;
        }
        var ea = new Expr(ga, _syms); var eb = new Expr(gb, _syms);
        int len = a.Count > 3 ? (int)ea.Eval(a[3]) : 4;
        uint pa = ea.Eval(a[2]), pb = eb.Eval(a[2]);
        var ba = ga.Read(pa, len); var bb = gb.Read(pb, len);
        int diffs = 0;
        for (int i = 0; i < len; i++)
            if (ba[i] != bb[i]) { if (diffs++ < 64) Console.WriteLine($"+0x{i:X}: {a[0]} {ba[i]:X2}  {a[1]} {bb[i]:X2}"); }
        Console.WriteLine($"{diffs} byte(s) differ in {len} ({a[0]} 0x{pa:X8}, {a[1]} 0x{pb:X8})");
        return 0;
    }

    static HashSet<int> FlagSet(Game g)
    {
        var words = g.Read(g.P(0xDCC014) + 0x20, 0x47 * 4);
        return Enumerable.Range(0, 0x47 * 32).Where(id => (BitConverter.ToUInt32(words, id / 32 * 4) & (1u << (id % 32))) != 0).ToHashSet();
    }
}
