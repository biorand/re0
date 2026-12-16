// Co-op trigger audit (issue #139, M6c). Reads every room script (nativePC/event/*.bes2) of a vanilla
// install, walks each active trigger's reachable code (branches, gosub, EventExec forks, wait_movie /
// wait_cancel skip targets) and sorts its ops into:
//   neutral       control flow, registers, flag/item/character reads, waits
//   presentation  this PC's camera, fades, letterbox, sound and scene display
//   partner       an op that only changes the AI partner (see PartnerOp)
//   derived       sets this PC's copy of room objects from synced story flags (EventProc 39)
//   localflag     SetLocalFlag: the room's local flags (*0xDCBEBC + 0x58), one PC's, never synced
//   effect        anything else (flags, items, doors, events, the controlled character, objects, ...)
// A local flag that the trigger reads itself, only sets to 1, and no trigger with other code touches
// is a once-per-room-load guard ("if !lf[n] { lf[n] = 1; ... }"); its write doesn't count.
// Verdicts (no effect op in any of them):
//   PartnerOnly   partner ops, and nothing else but guards / presentation: runs on neither PC
//   Local         (a) presentation / derived ops only, or (b) a partner-subject zone trigger (types
//                 4/5, subject 0x30000) whose only other writes are local flags: every PC runs its own
//   partner+localflag, localflag, neutral, effect, effect+partner: keep the condition type's class
// The op semantics are from the Jan 28 2025 re0hd.exe; see the wiki, Co-op "M6c trigger audit".
//
//   dotnet run --project tools/coop/trigger-audit -- <game dir> audit   one line per trigger
//   dotnet run --project tools/coop/trigger-audit -- <game dir> dump    the reachable ops per trigger
//   dotnet run --project tools/coop/trigger-audit -- <game dir> cpp     kBuiltInTriggerClasses rows
using IntelOrca.Biohazard.Mt.EventScript;
using O = IntelOrca.Biohazard.Mt.EventScript.EventScriptOpcode;

var game = args.Length > 0 ? args[0] : Environment.GetEnvironmentVariable("RE0_GAME_DIR") ?? throw new ArgumentException("usage: <game dir> [audit|dump|cpp]");
var mode = args.Length > 1 ? args[1] : "audit";
var bgRules = ReadBgChangeRules(Path.Combine(game, "nativePC", "scene", "bgchange.bct2"));
var variants = bgRules.GroupBy(r => r.Base).ToDictionary(g => g.Key, g => g.Select(r => r.Variant).ToList());
var counts = new SortedDictionary<string, int>(StringComparer.Ordinal);
var rows = new List<string>();
var scripts = new List<(string Stem, EventScriptFile File, Dictionary<int, List<EventScriptInstruction>> Walks)>();
foreach (var path in Directory.GetFiles(Path.Combine(game, "nativePC", "event"), "*.bes2").OrderBy(p => p, StringComparer.Ordinal))
{
    var file = new EventScriptFile(path);
    var w = new Dictionary<int, List<EventScriptInstruction>>();
    for (int t = 0; t < file.Triggers.Count; t++)
        if (!file.Triggers[t].IsDisabled)
            w[t] = Walk(file, (int)file.Triggers[t].CodeOffset);
    scripts.Add((Path.GetFileNameWithoutExtension(path), file, w));
}
var (objectTriggers, perPcFlags) = FindObjectTriggers(scripts);
var (sceneTriggers, handoffFlags) = FindSceneTriggers(scripts);
perPcFlags.UnionWith(handoffFlags);
var liveBgFlags = FindLiveBgChangeFlags(scripts, bgRules);
foreach (var (stem, file, walks) in scripts)
{
    for (int t = 0; t < file.Triggers.Count; t++)
    {
        var trig = file.Triggers[t];
        if (trig.IsDisabled)
            continue;
        var ops = walks[t];
        var cats = ops.Select(Categorize).ToList();
        var effects = ops.Where((_, k) => cats[k] == Cat.Effect).Select(o => o.Info.Name).Distinct().ToList();
        // Local flags written that aren't guards. A guard: read by the trigger, only ever set to 1 by
        // it, and touched by no trigger with other code (bt04 T11/T12 run the same code).
        var written = ops.Where(o => o.Opcode == O.SetLocalFlag).Select(LocalFlagOf).ToHashSet();
        var read = ops.Where(o => o.Opcode == O.GetLocalFlag).Select(LocalFlagOf).ToHashSet();
        var cleared = ops.Where(o => o.Opcode == O.SetLocalFlag && Convert.ToInt32(o.GetOperandValue(1)) != 1).Select(LocalFlagOf).ToHashSet();
        var others = walks.Where(kv => file.Triggers[kv.Key].CodeOffset != trig.CodeOffset).SelectMany(kv => kv.Value)
            .Where(o => o.Opcode is O.SetLocalFlag or O.GetLocalFlag).Select(LocalFlagOf).ToHashSet();
        var localFlags = written.Where(n => !read.Contains(n) || cleared.Contains(n) || others.Contains(n)).OrderBy(n => n).ToList();
        bool partnerZone = trig.ConditionType is 4 or 5 && (trig.Param2 & 0xFFFF0000u) == 0x30000;
        // A partner-zone trigger whose code is a controlled-zone trigger's of the same zone with the subjects swapped
        // (sh06 T11 = T10 on the partner): each PC's own twin already does it for its player.
        int twin = partnerZone ? TwinOf(file, walks, t) : -1;
        var verdict = twin >= 0 ? "PartnerOnly:twin"
            : objectTriggers.Contains((stem, t)) ? "Local:object"
            : sceneTriggers.Contains((stem, t)) ? "Local:scene"
            : effects.Count > 0
            ? (cats.Contains(Cat.Partner) ? "effect+partner" : "effect")
            : cats.Contains(Cat.Partner) ? (localFlags.Count > 0 ? "partner+localflag" : "PartnerOnly")
            : localFlags.Count > 0 ? (partnerZone ? "Local:partner-zone" : "localflag")
            : cats.Contains(Cat.Presentation) || cats.Contains(Cat.Derived) ? "Local:presentation"
            : "neutral";
        counts[verdict] = counts.GetValueOrDefault(verdict) + 1;
        var lf = localFlags.Count > 0 ? $"\tlocal=[{string.Join(",", localFlags)}]" : "";
        switch (mode)
        {
        case "audit":
            Console.WriteLine($"{verdict}\t{stem}\tT{t}\ttype={trig.ConditionType}\tp1=0x{trig.Param1:X}\tp2=0x{trig.Param2:X}\tops={ops.Count}\teffects=[{string.Join(",", effects)}]{lf}");
            break;
        case "dump":
            Console.WriteLine($"{verdict} {stem} T{t} type={trig.ConditionType} p1=0x{trig.Param1:X} p2=0x{trig.Param2:X}{lf.Replace('\t', ' ')}");
            for (int k = 0; k < ops.Count; k++)
                Console.WriteLine($"    {ops[k].Offset:X4} {cats[k],-12} {Fmt(ops[k])}");
            break;
        case "cpp":
            if (RoomId(stem) is not int room)
                break;
            string? cls = null, why = null;
            if (verdict == "PartnerOnly:twin")
            {
                cls = "PartnerOnly";
                why = $"the partner's copy of T{twin} (subject 0x20000, zone {trig.Param1}), which each PC runs for its own player";
            }
            else if (verdict == "PartnerOnly")
            {
                cls = "PartnerOnly";
                why = string.Join(", ", ops.Where((_, k) => cats[k] == Cat.Partner).Select(Short).Distinct());
            }
            else if (verdict.StartsWith("Local:") && trig.ConditionType is not (18 or 35 or 36)) // those are Local already
            {
                cls = "Local";
                why = verdict == "Local:partner-zone"
                    ? $"partner in zone {trig.Param1}: SetLocalFlag {string.Join("/", localFlags)}"
                    : verdict == "Local:object"
                    ? $"{string.Join(", ", ops.Where(o => o.Opcode == O.obj_move).Select(o => $"obj_move {o.GetOperandValue(0)}/{o.GetOperandValue(1)}").Distinct())}" +
                      $" (state flags {string.Join("/", ops.Where(o => o.Opcode is O.FlagSet or O.ResFlag).Select(StoryFlagOf).Distinct().Where(perPcFlags.Contains).OrderBy(n => n))}, per PC)"
                    : verdict == "Local:scene"
                    ? $"this PC's scene setup: {string.Join(", ", ops.Where(o => Categorize(o) == Cat.Effect && o.Opcode != O.FlagSet).Select(o => o.Info.Name).Distinct())}" +
                      string.Concat(ops.Where(o => o.Opcode == O.FlagSet && handoffFlags.Contains(StoryFlagOf(o))).Select(o => $", clears door flag {StoryFlagOf(o)} (per PC)").Distinct())
                    : string.Join(", ", ops.Where((_, k) => cats[k] is Cat.Presentation or Cat.Derived).Select(Short).Distinct());
            }
            if (cls != null)
                foreach (var id in new[] { room }.Concat(variants.GetValueOrDefault(room) ?? []).Distinct())
                    rows.Add($"        {{{id}, {t}, TriggerClass::{cls}}}, // {stem} T{t} (type {trig.ConditionType}): {why}");
            break;
        }
    }
}
foreach (var r in rows)
    Console.WriteLine(r);
if (mode == "cpp")
{
    Console.WriteLine("    // kPerPcFlags (flag_sync.h):");
    Console.WriteLine($"        {string.Join(", ", perPcFlags.OrderBy(n => n))},");
    Console.WriteLine("    // kLiveBgChangeFlags (story_sync.h):");
    Console.WriteLine($"        {string.Join(", ", liveBgFlags.OrderBy(n => n))},");
}
Console.Error.WriteLine(string.Join(", ", counts.Select(kv => $"{kv.Key} {kv.Value}")));

// The type 4/5 trigger of the same zone with subject 0x20000 whose reachable code is trigger t's with 0x30000 and
// 0x20000 swapped, or -1.
static int TwinOf(EventScriptFile file, Dictionary<int, List<EventScriptInstruction>> walks, int t)
{
    var trig = file.Triggers[t];
    string Code(int k, bool swap) => string.Join("\n", walks[k].Select(o => o.Info.Name + " " + (o.Info.Name is "jmp" or "je" or "jne" or "gosub" or "loop" ? "" : string.Join(",", Enumerable.Range(0, o.Info.Operands.Count)
        .Select(i => o.GetOperandValue(i)?.ToString() is string v && swap && (v == "196608" || v == "131072") ? (v == "196608" ? "131072" : "196608") : o.GetOperandValue(i)?.ToString())))));
    var mine = Code(t, true);
    foreach (var (k, _) in walks)
    {
        var o = file.Triggers[k];
        if (k != t && o.ConditionType == trig.ConditionType && o.Param1 == trig.Param1 && (o.Param2 & 0xFFFF0000u) == 0x20000 && Code(k, false) == mine)
            return k;
    }
    return -1;
}

// Engine room id (0..174) of a main-game script stem: stage base + the two hex digits. Leech Hunter
// scripts (sh00b, ...) aren't loaded by the main game.
static int? RoomId(string stem)
{
    if (stem.Length != 4)
        return null;
    int stage = stem[..2] switch { "tr" => 0, "sh" => 36, "dm" => 86, "ch" => 99, "bt" => 132, "pl" => 141, _ => -1 };
    return stage < 0 ? null : stage + Convert.ToInt32(stem[2..], 16);
}

// bgchange.bct2: per base room, its rules {flag, variant} (the variants run the base room's script).
static List<(int Base, int Flag, int Variant)> ReadBgChangeRules(string path)
{
    var d = File.ReadAllBytes(path);
    var rules = new List<(int, int, int)>();
    int n = BitConverter.ToInt32(d, 8), o = 12;
    for (int i = 0; i < n; i++)
    {
        int b = BitConverter.ToUInt16(d, o), c = BitConverter.ToUInt16(d, o + 2);
        o += 4;
        for (int k = 0; k < c; k++, o += 4)
            rules.Add((b, BitConverter.ToUInt16(d, o), BitConverter.ToUInt16(d, o + 2)));
    }
    return rules;
}

static bool IsActionType(uint type) => type is 1 or 2 or 8 or 30 or 31;
static bool IsStoryFlagOp(EventScriptInstruction i) => i.Opcode is O.ResFlag or O.ResFlagMB or O.ResFlagF or O.RegFlag or O.RegFlagMB
    or O.RegFlagF or O.ParamFlagMB or O.FlagParamMB or O.FlagSet or O.FlagSetMB or O.FlagSetF;
static int StoryFlagOf(EventScriptInstruction i) => Convert.ToInt32(i.GetOperandValue(0));

// Object triggers (co-op, tr15's sliding door): automatic triggers (no Action condition) whose only effects are
// obj_move steps and story flags that nothing else touches. Such a trigger restarts every frame while its
// condition holds and moves the object one step per run (tr08 T17 opens the powered door while somebody stands
// in zone 8, T10 closes it while nobody is in zone 7, T9 starts it): a run on one PC sent to the other is
// replayed once per streak, so the other PC's object moved one step. They become Local (each PC animates its
// own object, for both characters, as in single-player), and their state flags per PC (not synced): with them
// synced, the other PC's run read the first PC's "open" and skipped its own start. A flag is per PC only if
// every read and write of it, in every script, is in these triggers of one script (fixed point).
static (HashSet<(string, int)>, HashSet<int>) FindObjectTriggers(
    List<(string Stem, EventScriptFile File, Dictionary<int, List<EventScriptInstruction>> Walks)> scripts)
{
    var cand = new HashSet<(string, int)>();
    foreach (var (stem, file, walks) in scripts)
        foreach (var (t, ops) in walks)
        {
            if (IsActionType(file.Triggers[t].ConditionType) || !ops.Any(o => o.Opcode == O.obj_move))
                continue;
            if (ops.All(o => Categorize(o) is Cat.Neutral or Cat.Presentation || o.Opcode is O.obj_move or O.FlagSet))
                cand.Add((stem, t));
        }
    while (true)
    {
        var flags = new HashSet<int>();
        foreach (var (stem, _, walks) in scripts)
            foreach (var (t, ops) in walks)
                if (cand.Contains((stem, t)))
                    flags.UnionWith(ops.Where(o => o.Opcode == O.FlagSet).Select(StoryFlagOf));
        var bad = new HashSet<int>();
        foreach (var f in flags)
        {
            // A trigger that only clears the flag is the object's load state (tr07 T2, tr09 T1 and tr0f T1, the doors into
            // tr08, clear 103: the door object loads closed): each PC does that for its own copy.
            var touchers = scripts.SelectMany(s => s.Walks.Where(kv => kv.Value.Any(o => IsStoryFlagOp(o) && StoryFlagOf(o) == f)
                    && !kv.Value.Where(o => IsStoryFlagOp(o) && StoryFlagOf(o) == f).All(o => o.Opcode == O.FlagSet && Convert.ToInt32(o.GetOperandValue(1)) == 0))
                .Select(kv => (s.Stem, kv.Key))).Distinct().ToList();
            if (touchers.Any(x => !cand.Contains(x)) || touchers.Select(x => x.Stem).Distinct().Count() > 1)
                bad.Add(f);
        }
        var drop = cand.Where(c => scripts.First(s => s.Stem == c.Item1).Walks[c.Item2]
            .Any(o => o.Opcode == O.FlagSet && bad.Contains(StoryFlagOf(o)))).ToList();
        if (drop.Count == 0)
            return (cand, flags);
        cand.ExceptWith(drop);
    }
}

// Scene triggers (co-op, open items day 16 Dec 2026): type 41 ("this PC's scene changed": it fires on the PC whose
// player came into the room) whose effects only set up that PC's view of the room: object ops (from synced flags),
// BGM flags, scene_disp_on, and clearing a door hand-off flag. As RoomAuto the second player into a room didn't run
// them (the room's owner had arrived earlier, and its scene didn't change): pl0b T8 / pl13 T11 turn the display back
// on after pl0b T3 / pl13 T4's door (scene_disp_off) and put the turning wall (112/125) and the lift (112/87) where
// the flags say. They become Local. A hand-off flag (408) is set to 1 only by door Action triggers (type 31) and
// read and cleared only by these: it means "this PC came through that door", so it is per PC (two players crossing
// the same pair of doors would clear each other's).
static (HashSet<(string, int)>, HashSet<int>) FindSceneTriggers(
    List<(string Stem, EventScriptFile File, Dictionary<int, List<EventScriptInstruction>> Walks)> scripts)
{
    var cand = new HashSet<(string, int)>();
    foreach (var (stem, file, walks) in scripts)
        foreach (var (t, ops) in walks)
            if (file.Triggers[t].ConditionType == 41 && ops.Any(o => Categorize(o) == Cat.Effect))
                cand.Add((stem, t));
    // Flags the candidates clear: hand-off flags if every nonzero write is in a door trigger and every other op is in a candidate.
    var handoff = new HashSet<int>();
    foreach (var f in cand.SelectMany(c => scripts.First(s => s.Stem == c.Item1).Walks[c.Item2])
                 .Where(o => o.Opcode == O.FlagSet && Convert.ToInt32(o.GetOperandValue(1)) == 0).Select(StoryFlagOf).Distinct())
    {
        bool ok = true;
        foreach (var (stem, file, walks) in scripts)
            foreach (var (t, ops) in walks)
                foreach (var o in ops.Where(o => IsStoryFlagOp(o) && StoryFlagOf(o) == f))
                {
                    bool setsNonZero = o.Opcode is O.FlagSet or O.FlagSetMB or O.FlagSetF && Convert.ToInt32(o.GetOperandValue(1)) != 0;
                    if (setsNonZero ? file.Triggers[t].ConditionType != 31 : !cand.Contains((stem, t)))
                        ok = false;
                }
        if (ok)
            handoff.Add(f);
    }
    var allowed = new HashSet<O> { O.obj_move, O.obj_rotate, O.ObjVisibleType, O.ObjInvisibleType, O.anim_settype, O.anim_settype2,
        O.anim_settypeend, O.SetBGMFlag, O.EnvBgmSet };
    cand.RemoveWhere(c => scripts.First(s => s.Stem == c.Item1).Walks[c.Item2]
        .Any(o => Categorize(o) == Cat.Effect && !allowed.Contains(o.Opcode) && !(o.Opcode == O.FlagSet && handoff.Contains(StoryFlagOf(o)))));
    return (cand, handoff);
}
// bgchange flags that change a room's variant live (co-op, tr15's power): every trigger that writes the flag
// also runs CheckBgChange (0x569270), which in single-player swaps the controlled character's room and the
// partner's to the new variant at once. The other player's PC gets only the flag (the trigger isn't replayed
// in another room), so it runs CheckBgChange itself when one of these flags arrives. tr07 T7 (the new game's
// set-up, before anybody is in those rooms) doesn't count, nor bt00 T4 (the Training Facility's first visit, once:
// it sets 129 again in case; 129's writers are sh07 T7-T9, the observatory's dome, which swap sh07 and sh1c). A flag with a writer that doesn't swap (dm02 T5's
// 192, bt02 T14's 247, pl0b T6's 253, ...) keeps the old variant until the next load, as in single-player.
static HashSet<int> FindLiveBgChangeFlags(
    List<(string Stem, EventScriptFile File, Dictionary<int, List<EventScriptInstruction>> Walks)> scripts,
    List<(int Base, int Flag, int Variant)> rules)
{
    var live = new HashSet<int>();
    foreach (var f in rules.Select(r => r.Flag).Distinct())
    {
        var writers = scripts.SelectMany(s => s.Walks.Where(kv => !(s.Stem == "tr07" && kv.Key == 7) && !(s.Stem == "bt00" && kv.Key == 4)
                && kv.Value.Any(o => o.Opcode is O.FlagSet or O.FlagSetMB or O.FlagSetF && StoryFlagOf(o) == f))
            .Select(kv => kv.Value)).ToList();
        if (writers.Count > 0 && writers.All(ops => ops.Any(o => o.Opcode is O.CheckBgChange or O.CheckBgChange2)))
            live.Add(f);
    }
    return live;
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
        // 0x56ACE0 -> 0x583260: jump table 0x5834D8 by id (wiki Co-op "EventProc handlers").
        switch (i.GetUInt16(0))
        {
        case 37:
            // 0x57E860: r0 = 1.0 if the partner (0x96CD30) plays motion 0x70 (0x50E0A0), else 0.
            return Cat.Neutral;
        case 19:
            // 0x585640: once per period of the script manager's timer (+0x2C): SE 0xA2B and 0xA08,
            // and 0x50CA20 on the controlled unit, a short blinking effect (thunder and lightning).
            return Cat.Presentation;
        case 33:
        case 34:
        case 35:
            // 0x582310 / 0x583F90 / 0x582870: if the partner was left in room 65 (sh1d) / 10 (tr0a) /
            // 164 (pl17) with flags (0xB9 set, 0xB2 clear / 0x6F / 0x11D or 0x11E) and doesn't play
            // motion 0x73 / 0x71 / 0x78: playerChange(0), PlayerEventStart 4 / 1 / 8 (cPlayerThink: that
            // motion, think state 15), playerChange(0): poses the partner. 34 also sets tr0a's objects
            // 0x28/0x29 to the end of motion 2. In co-op zap=0 blocks playerChange(0) at their call
            // sites, so they would pose this PC's own player.
            return Cat.Partner;
        case 39:
            // 0x57EDA0: rotates the current room's objects 0x92 / 0x93 (type 0x70) by the 4-bit story
            // flags 0x1A8 / 0x1AC (0x57EC70). Absolute, from synced flags.
            return Cat.Derived;
        default:
            return Cat.Effect;
        }
    case O.scene_disp_on:
    case O.scene_disp_off:
        // 0x56FC90 / 0x56FBD0: clear / set game-state bit 0x40 (sGameState+0x50, this PC's). Read by
        // the scene render (0x63B620), a drawn object (0x654D70), BGM (0x646E30), the menu key
        // (0x5BF1D0), cRoomPhaseMain vtable+8 (0x608A70) and the type-37 tick countdown (0x566F70).
        return Cat.Presentation;
    case O.SetLocalFlag:
        // 0x577F50: bit n of *0xDCBEBC + 0x58 (cleared on room unload; not in sFlag, not synced).
        return Cat.LocalFlag;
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

// The op and its first operand (the subject of a character op, the id of EventProc).
static string Short(EventScriptInstruction i)
{
    if (i.OperandCount == 0)
        return i.Info.Name;
    var v = i.GetOperandValue(0);
    return $"{i.Info.Name} {(v is uint u ? $"0x{u:X}" : v)}";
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

static int LocalFlagOf(EventScriptInstruction i) => Convert.ToInt32(i.GetOperandValue(0));

enum Cat { Neutral, Presentation, Partner, Derived, LocalFlag, Effect }
