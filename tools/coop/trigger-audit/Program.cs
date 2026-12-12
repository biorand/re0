// Co-op trigger audit (issue #139, M6c). Reads every room script (nativePC/event/*.bes2) of a vanilla
// install, walks each active trigger's reachable code (branches, gosub, EventExec forks, wait_movie /
// wait_cancel skip targets) and sorts its ops into:
//   neutral       control flow, registers, flag/item/character reads, waits
//   presentation  this PC's camera, fades, letterbox and sound
//   partner       an op that only changes the AI partner (see PartnerOp)
//   effect        anything else (flags, items, doors, events, the controlled character, objects, ...)
// A trigger is PartnerOnly when it has at least one partner op, no effect op (presentation is allowed).
// The op semantics are from the Jan 28 2025 re0hd.exe; see the wiki, Co-op "M6c trigger audit".
//
//   dotnet run --project tools/coop/trigger-audit -- <game dir> audit   one line per trigger
//   dotnet run --project tools/coop/trigger-audit -- <game dir> dump    the reachable ops per trigger
//   dotnet run --project tools/coop/trigger-audit -- <game dir> cpp     kBuiltInTriggerClasses rows
using IntelOrca.Biohazard.Mt.EventScript;
using O = IntelOrca.Biohazard.Mt.EventScript.EventScriptOpcode;

var game = args.Length > 0 ? args[0] : Environment.GetEnvironmentVariable("RE0_GAME_DIR") ?? throw new ArgumentException("usage: <game dir> [audit|dump|cpp]");
var mode = args.Length > 1 ? args[1] : "audit";
var variants = ReadBgChange(Path.Combine(game, "nativePC", "scene", "bgchange.bct2"));
var counts = new SortedDictionary<string, int>(StringComparer.Ordinal);
var rows = new List<string>();
foreach (var path in Directory.GetFiles(Path.Combine(game, "nativePC", "event"), "*.bes2").OrderBy(p => p, StringComparer.Ordinal))
{
    var stem = Path.GetFileNameWithoutExtension(path);
    var file = new EventScriptFile(path);
    for (int t = 0; t < file.Triggers.Count; t++)
    {
        var trig = file.Triggers[t];
        if (trig.IsDisabled)
            continue;
        var ops = Walk(file, (int)trig.CodeOffset);
        var cats = ops.Select(Categorize).ToList();
        var effects = ops.Where((_, k) => cats[k] == Cat.Effect).Select(o => o.Info.Name).Distinct().ToList();
        var verdict = effects.Count > 0
            ? (cats.Contains(Cat.Partner) ? "effect+partner" : "effect")
            : cats.Contains(Cat.Partner) ? "PartnerOnly"
            : cats.Contains(Cat.Presentation) ? "presentation" : "neutral";
        counts[verdict] = counts.GetValueOrDefault(verdict) + 1;
        switch (mode)
        {
        case "audit":
            Console.WriteLine($"{verdict}\t{stem}\tT{t}\ttype={trig.ConditionType}\tp1=0x{trig.Param1:X}\tp2=0x{trig.Param2:X}\tops={ops.Count}\teffects=[{string.Join(",", effects)}]");
            break;
        case "dump":
            Console.WriteLine($"{verdict} {stem} T{t} type={trig.ConditionType} p1=0x{trig.Param1:X} p2=0x{trig.Param2:X}");
            for (int k = 0; k < ops.Count; k++)
                Console.WriteLine($"    {ops[k].Offset:X4} {cats[k],-12} {Fmt(ops[k])}");
            break;
        case "cpp":
            if (verdict == "PartnerOnly" && RoomId(stem) is int room)
                foreach (var id in new[] { room }.Concat(variants.GetValueOrDefault(room) ?? []))
                    rows.Add($"        {{{id}, {t}, TriggerClass::PartnerOnly}}, // {stem} T{t} (type {trig.ConditionType}): {string.Join(", ", ops.Where((_, k) => cats[k] == Cat.Partner).Select(Fmt).Distinct())}");
            break;
        }
    }
}
foreach (var r in rows)
    Console.WriteLine(r);
Console.Error.WriteLine(string.Join(", ", counts.Select(kv => $"{kv.Key} {kv.Value}")));

// Engine room id (0..174) of a main-game script stem: stage base + the two hex digits. Leech Hunter
// scripts (sh00b, ...) aren't loaded by the main game.
static int? RoomId(string stem)
{
    if (stem.Length != 4)
        return null;
    int stage = stem[..2] switch { "tr" => 0, "sh" => 36, "dm" => 86, "ch" => 99, "bt" => 132, "pl" => 141, _ => -1 };
    return stage < 0 ? null : stage + Convert.ToInt32(stem[2..], 16);
}

// bgchange.bct2: base room -> its variant rooms (they run the base room's script).
static Dictionary<int, List<int>> ReadBgChange(string path)
{
    var d = File.ReadAllBytes(path);
    var map = new Dictionary<int, List<int>>();
    int n = BitConverter.ToInt32(d, 8), o = 12;
    for (int i = 0; i < n; i++)
    {
        int b = BitConverter.ToUInt16(d, o), c = BitConverter.ToUInt16(d, o + 2);
        o += 4;
        for (int k = 0; k < c; k++, o += 4)
        {
            if (!map.TryGetValue(b, out var list))
                map[b] = list = [];
            list.Add(BitConverter.ToUInt16(d, o + 2));
        }
    }
    return map;
}

static Cat Categorize(EventScriptInstruction i)
{
    switch (i.Opcode)
    {
    case O.nop: case O.frame: case O.wait: case O.jmp: case O.exit: case O.je: case O.jl: case O.jg:
    case O.loop: case O.loopReg: case O.gosub: case O.ret: case O.EventExec: case O.wait_movie: case O.wait_cancel:
    case O.CmpResult: case O.CmpRegImm: case O.CmpLoopImm: case O.CmpResultFloat: case O.CmpResultFlag:
    case O.ResFlag: case O.ResFlagMB: case O.ResFlagF: case O.ResReg: case O.ResLoop: case O.ResRand: case O.ResParam:
    case O.RegRes: case O.RegImm: case O.RegFlag: case O.RegFlagMB: case O.RegFlagF:
    case O.ResSurfFront: case O.ResSurfFoot: case O.ResSurfFootFront: case O.ResSurfFootType:
    case O.GetEnemyFlag: case O.ActFlagCheck: case O.GetBGMFlag: case O.GetLocalFlag: case O.GetEffectFlag: case O.GetEffectFlagMB:
    case O.item_check: case O.PlayerCheck: case O.SubCheck: case O.SubAreaCheck: case O.TraceCheck:
    case O.InRoomCheck: case O.NotOnSomeBody: case O.NotOnSomebody: case O.NotOnBoth: case O.YPosCheck:
    case O.anim_checktype: case O.player_check_animno: case O.SceneCheck: case O.SceneCheck2:
    case O.CheckCamera: case O.EventCamCheck: case O.OnCameraBit: case O.FenceRotCheck: case O.seloopcheck:
    case O.ChunkCheck: case O.DeathCheck: case O.SetDeltaTimer: case O.CheckDeltaTimer: case O.EventProcWait:
        return Cat.Neutral;
    case O.EventProc:
        // 0x56ACE0 -> 0x583260: jump table 0x5834D8 by id. Only ids read here are neutral:
        // 37 = 0x57E860, r0 = 1.0 if the partner (0x96CD30) plays motion 0x70 (0x50E0A0), else 0.
        return i.GetUInt16(0) == 37 ? Cat.Neutral : Cat.Effect;
    case O.CamChange: case O.CamChange2: case O.CamChangeNS: case O.CamChangeArea: case O.CamChkTypeReset:
    case O.cinein: case O.cinein2: case O.cineout: case O.cineout2: case O.cineinW: case O.cineoutW:
    case O.FadeIn: case O.FadeIn_Wait: case O.FadeOut: case O.FadeOut_Wait: case O.FadeColor:
    case O.se: case O.sewait: case O.seloop: case O.seloopstop: case O.seloop_volume: case O.SE_StopAll:
    case O.SePush: case O.SePop: case O.BgSePause: case O.BgSeContinue: case O.SpcSoundVolSet:
    case O.rumble: case O.rumb_stop: case O.RumbleStop:
    case O.CutChangePause: case O.CutChangeContinue: case O.StartCutChangeFilter: case O.NoChangeCutChangeFilter: case O.EndCutChangeFilter:
        return Cat.Presentation;
    case O.PlayerEventStart:
        // 0x56B990 -> 0x4EC700: think vtable +0x48 (unit, n) on both sPlayer units (+0x2C, +0x3C).
        // cPlayerThink (0x4F9A20) acts on n = 1, 4, 8 only; cPlayerSubThink (0x4F4550), the partner
        // AI, on n = 0, 2, 6 only.
        return i.GetInt32(0) is 0 or 2 or 6 ? Cat.Partner : Cat.Effect;
    case O.ChPosSet: case O.CharAddY: case O.CorrectPos: case O.CorrectPos2:
    case O.DispWeapon: case O.HideWeapon: case O.PlayerEquip: case O.ResetAccessary:
    case O.Player_AnimSet: case O.Player_AnimSet2: case O.Player_Anim_SetSpeed: case O.Player_Reset: case O.Player_Reset2:
    case O.NeckRotation: case O.PlayerDisp: case O.PlayerAnimPause: case O.anim_WaitType:
        // U4 operand 0 is the character: 0x20000 the controlled one, 0x30000 the partner.
        return i.GetUInt32(0) == 0x30000 ? Cat.Partner : Cat.Effect;
    default:
        return Cat.Effect;
    }
}

static string Fmt(EventScriptInstruction i)
{
    var parts = new List<string>();
    for (int k = 0; k < i.OperandCount; k++)
    {
        var v = i.GetOperandValue(k);
        parts.Add(v switch { uint u => $"0x{u:X}", _ => $"{v}" });
    }
    return parts.Count == 0 ? i.Info.Name : $"{i.Info.Name} {string.Join(", ", parts)}";
}

static List<EventScriptInstruction> Walk(EventScriptFile file, int start)
{
    var seen = new SortedDictionary<int, EventScriptInstruction>();
    var work = new Stack<int>();
    work.Push(start);
    while (work.Count > 0)
    {
        var pc = work.Pop();
        while (!seen.ContainsKey(pc) && file.TryGetInstructionAtOffset(pc, out var ins))
        {
            seen[pc] = ins;
            if (ins.HasBranchTarget && ins.BranchTargetOffset is uint target && target != 0)
                work.Push((int)target);
            if (ins.Opcode is O.jmp or O.exit or O.ret)
                break;
            pc += ins.Length;
        }
    }
    return seen.Values.ToList();
}

enum Cat { Neutral, Presentation, Partner, Effect }
