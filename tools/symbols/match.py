"""Name re0hd.exe (PC, x86) functions from the Switch build's symbols.

Stages, each adding PC -> Switch function pairs:
  1. dti     MT DTI objects matched by registered name; their getDTI functions
  2. vtable  vtables of matched classes, slot by slot
  3. string  functions sharing a string (or a set of strings) that no other function on either side has
  4. call    call-graph propagation: inside matched pairs, calls in the same order name each other
  then tables, address order, graph (shared matched callers and callees, in any order), layout (a class's methods
  in MSVC decorated-name order) and data (globals), and re0hd.overrides.txt: names checked by hand, which win over
  everything and, when they name a Switch function, anchor the call-graph stages.

usage: python match.py <switch main.nso (uncompressed)> <re0hd.exe (Steamless-unpacked)> <out dir> [repo root]
"""

import collections
import hashlib
import math
import os
import pickle
import re
import struct
import sys
import uuid

import analysis
from pcbin import PcBinary
from switchbin import SwitchBinary, SwitchDti

SEGMAX = int(os.environ.get("SEGMAX", "1000000"))
SIMILAR_ALL = os.environ.get("SIMILAR_ALL", "0") == "1"
PRIORITY = {"manual": 5, "dti": 4, "vtable": 3, "table": 2, "string": 2, "call": 1, "order": 1, "graph": 1, "layout": 1}
WEAK_METHODS = ("call", "order", "graph", "layout")


def split_method(name):
    """(class, method) of a demangled name: split at the last '::' outside template arguments, before the parameters."""
    depth, end, i = 0, len(name), 0
    while i < len(name):
        if name.startswith("operator()", i):
            i += len("operator()")
            continue
        ch = name[i]
        if ch == "<":
            depth += 1
        elif ch == ">":
            depth -= 1
        elif ch == "(" and depth == 0:
            end = i
            break
        i += 1
    q = name[:end]
    depth, cut = 0, -1
    for i, ch in enumerate(q):
        if ch == "<":
            depth += 1
        elif ch == ">":
            depth -= 1
        elif depth == 0 and q.startswith("::", i):
            cut = i
    return (q[:cut], q[cut + 2 :]) if cut >= 0 else ("", q)


def layout_key(cls, method):
    """MSVC lays out a class's methods (within one source file) in decorated-name order: '?name@Class@@...'.
    Constructors, destructors and operators (??0, ??1, ??2...) don't follow it reliably, so they get no key."""
    last = cls.split("::")[-1].split("<")[0]
    if not cls or method in (last, "~" + last) or method.startswith("operator") or "<" in method or "`" in method:
        return None
    return method + "@"


def collapse_dtors(slots):
    """Itanium vtables hold two destructor slots (D1 complete, D0 deleting); MSVC has one (scalar deleting)."""
    out = []
    i = 0
    while i < len(slots):
        s = slots[i]
        # The complete-object slot may resolve to an alias (a base's D2), so match on "~" rather than D1.
        if "~" in s.name and i + 1 < len(slots) and slots[i + 1].mangled.endswith("D0Ev"):
            out.append(slots[i + 1])
            i += 2
            continue
        out.append(s)
        i += 1
    return out


class Matcher:
    def __init__(self, sw, pc, report):
        self.sw = sw
        self.pc = pc
        self.report = report
        self.votes = collections.defaultdict(collections.Counter)  # pc func -> Counter((sw func, method))
        self.data_names = {}  # pc address -> (name, method) for non-function addresses (DTIs, vtables)
        self.check = collections.Counter()  # (method, "agree"/"disagree") against earlier, stronger pairs
        self.call_meta = {}  # pc func -> (votes, evidence kinds, PC functions proposed for the same Switch function)
        self.data_pairs = {}  # pc data address -> switch data address (DTI objects, vtable address points)
        self.sw_name = {}
        for sym in sw.symbols:
            if sym.kind == "FUNC":
                self.sw_name.setdefault(sym.address, sym.name)
        self.ppg = None  # set before the string/call stages, for the arity check
        self.overload_runs = self.overloads_reversed = 0
        self.pc_vtables = {}  # pc DTI -> (vtable start, slot words, slot names, getDTI slot index, class name)
        self.pc_names = {}  # pc address -> (name, method) for names that don't come from a Switch function

    def arity_conflict(self, pa, sa):
        """The PC function's ret N contradicts the parameters in the Switch name."""
        if os.environ.get("ARITY_FILTER", "1") == "0":
            return False
        pf = self.ppg.funcs.get(pa) if self.ppg else None
        name = self.sw_name.get(sa)
        if pf is None or name is None:
            return False
        return analysis.arity_ok(pf, name) is False

    # ---- pairing -----------------------------------------------------------------------------------------------

    def vote(self, pc_addr, sw_addr, method, n=1):
        if method in WEAK_METHODS and pc_addr in self.pc_names and not self.pc_names[pc_addr][0].startswith("FID_conflict"):
            return  # named from the PC side (runtime library, import, PC-only class): weak evidence doesn't override
        self.votes[pc_addr][(sw_addr, method)] += n

    def best(self, pc_addr):
        """The current Switch match of a PC function: highest-priority method, then most votes."""
        c = self.votes.get(pc_addr)
        if not c:
            return None
        (sw_addr, method), _ = max(c.items(), key=lambda kv: (PRIORITY[kv[0][1]], kv[1]))
        return sw_addr, method

    def pairs(self):
        out = {}
        for a in self.votes:
            b = self.best(a)
            if b:
                out[a] = b[0]
        return out

    # ---- stage 1 + 2: DTIs and vtables -------------------------------------------------------------------------

    def stage_dti_vtable(self):
        sw, pc, report = self.sw, self.pc, self.report
        sw_dti = sw.dtis()
        pc_dti = pc.dtis()
        report(f"Switch DTIs decoded: {len(sw_dti)}; PC DTIs: {len(pc_dti)} (MtDTI ctor at {pc.mtdti_ctor:#x})")
        sw_by_name = collections.defaultdict(list)
        for d in sw_dti.values():
            sw_by_name[d.name].append(d)
        pc_by_name = collections.defaultdict(list)
        for d in pc_dti.values():
            pc_by_name[d.name].append(d)
        pairs = [(p[0], sw_by_name[n][0]) for n, p in pc_by_name.items() if len(p) == 1 and len(sw_by_name.get(n, [])) == 1]
        # Fallback for Switch DTIs whose constructor call wasn't decoded: the tail of the DTI symbol's class name.
        decoded = {d.address for d in sw_dti.values()}
        tails = collections.defaultdict(list)
        for s in sw.symbols:
            if s.kind == "OBJECT" and s.name.endswith("::DTI") and s.address not in decoded:
                parts = s.name[: -len("::DTI")].split("::")
                for k in range(len(parts)):
                    tails["::".join(parts[k:])].append(s)
        paired = {p.address for p, _ in pairs}
        for n, p in pc_by_name.items():
            if len(p) == 1 and p[0].address not in paired and n not in sw_by_name and len(tails.get(n, [])) == 1:
                s = tails[n][0]
                pairs.append((p[0], SwitchDti(s.address, n, s.name[: -len("::DTI")], 0, 0)))
        report(f"DTIs matched: {len(pairs)}  (PC-only names: {sum(1 for n in pc_by_name if n not in sw_by_name)})")

        sw_init = {}  # Switch DTI -> static initializer is not tracked; PC initializers are named from the class.
        getdti = pc.getdti_functions(pc_dti)
        sw_getdti = {}
        for s in sw.symbols:
            if s.kind == "FUNC" and s.name.endswith("::getDTI() const"):
                sw_getdti.setdefault(s.name[: -len("::getDTI() const")], s.address)
        for p, s in pairs:
            cls = s.cls or s.name
            self.data_names[p.address] = (f"{cls}::DTI", "dti")
            self.data_pairs[p.address] = s.address
            if p.init:
                self.data_names[p.init] = (f"`dynamic initializer for '{cls}::DTI''", "dti")
            for f in getdti.get(p.address, []):
                if cls in sw_getdti:
                    self.vote(f, sw_getdti[cls], "dti")

        sw_vt = {cls: collapse_dtors(slots) for cls, slots in sw.vtables()}
        sw_vt_addr = {}
        for s_ in sw.symbols:
            if s_.kind == "OBJECT" and s_.mangled.startswith("_ZTV") and s_.name.startswith("{vtable("):
                sw_vt_addr[s_.name[len("{vtable(") : -2]] = s_.address
        tried = matched = slots_named = 0
        for p, s in pairs:
            cls = s.cls
            if not cls:
                continue
            for vcls, hint in ((cls, None), (cls + "::MyDTI", p.mydti_vtable or None)):
                slots = sw_vt.get(vcls)
                if not slots:
                    continue
                tried += 1
                starts = set()
                if hint:
                    starts.add(hint)
                else:
                    idx = next((i for i, f in enumerate(slots) if f.name.endswith("::getDTI() const")), None)
                    if idx is None:
                        continue
                    for f in getdti.get(p.address, []):
                        for ref in pc.dword_refs(f, pc.rdata):
                            starts.add(ref - 4 * idx)
                good = []
                for st in starts:
                    words = [pc.u32(st + 4 * i) for i in range(len(slots))]
                    inner = pc.rdata_code_refs_between(st + 1, st + 4 * len(slots))
                    if all(pc.in_text(w) for w in words) and st in pc.rdata_code_refs() and not inner:
                        good.append((st, words))
                if len(good) != 1:
                    continue
                st, words = good[0]
                slots = self.order_overloads(slots, words)
                matched += 1
                self.data_names[st] = (f"{vcls}::`vftable'", "vtable")
                if vcls in sw_vt_addr:
                    self.data_pairs[st] = sw_vt_addr[vcls] + 16  # Itanium address point
                if vcls == cls:
                    gi = next((i for i, f in enumerate(slots) if f.name.endswith("::getDTI() const")), None)
                    self.pc_vtables[p.address] = (st, words, [f.name for f in slots], gi, cls)
                for w, f in zip(words, slots):
                    if f.defined and f.address:
                        self.vote(w, f.address, "vtable")
                        slots_named += 1
        report(f"Vtables matched: {matched} of {tried}; slot pairs: {slots_named}; overload runs: {self.overload_runs},"
               f" reversed: {self.overloads_reversed}")
        self.stage_pc_only_classes(pc_dti, {p.address for p, _ in pairs}, getdti)

    @staticmethod
    def rename_method(base_name, cls):
        """sSound::NativeSystem::foo(int) -> <cls>::foo(int); ~Base() -> ~<cls's last part>()."""
        sn = analysis.short_name(base_name)
        pos = base_name.rfind(sn + "(") if "(" in base_name else base_name.rfind(sn)
        tail = base_name[pos:] if pos >= 0 else sn + "()"
        if sn.startswith("~"):
            tail = "~" + cls.split("::")[-1] + tail[len(sn):]
        return f"{cls}::{tail}"

    def stage_pc_only_classes(self, pc_dti, paired, getdti):
        """Classes only the PC build has (XAudio2, PC options, ...): name the DTI, getDTI, MyDTI and the vtable slots
        they override, from the parent class's vtable."""
        pc, report = self.pc, self.report
        todo = [d for d in pc_dti.values() if d.address not in paired]
        named_classes = slots = 0
        progress = True
        while todo and progress:
            progress = False
            rest = []
            for d in todo:
                parent = self.pc_vtables.get(d.parent)
                if parent is None and d.parent in {x.address for x in todo}:
                    rest.append(d)  # wait for the parent
                    continue
                progress = True
                cls = d.name
                if "::" not in cls and parent is not None and "::" in parent[4]:
                    ns = parent[4].rsplit("::", 1)[0]
                    if ns and ns[0].islower():
                        cls = f"{ns}::{cls}"  # the parent's namespace (MT registers names without game::...)
                named_classes += 1
                self.data_names[d.address] = (f"{cls}::DTI", "class")
                if d.init:
                    self.data_names[d.init] = (f"`dynamic initializer for '{cls}::DTI''", "class")
                for f in getdti.get(d.address, []):
                    self.pc_names[f] = (f"{cls}::getDTI() const", "class")
                if d.mydti_vtable:
                    self.data_names[d.mydti_vtable] = (f"{cls}::MyDTI::`vftable'", "class")
                    w0, w1 = pc.u32(d.mydti_vtable), pc.u32(d.mydti_vtable + 4)
                    if pc.in_text(w1):
                        self.pc_names.setdefault(w1, (f"{cls}::MyDTI::newInstance() const", "class"))
                if parent is None or parent[3] is None:
                    continue
                pst, pwords, pnames, gi, _ = parent
                starts = set()
                for f in getdti.get(d.address, []):
                    for ref in pc.dword_refs(f, pc.rdata):
                        starts.add(ref - 4 * gi)
                starts = [st for st in starts if st in pc.rdata_code_refs()]
                if len(starts) != 1:
                    continue
                st = starts[0]
                n = 0
                while n < 1000 and pc.in_text(pc.u32(st + 4 * n)) and (n == 0 or not pc.rdata_code_refs_between(st + 4 * n, st + 4 * n + 1)):
                    n += 1
                if n < len(pwords):
                    continue
                words = [pc.u32(st + 4 * i) for i in range(n)]
                names = []
                self.data_names[st] = (f"{cls}::`vftable'", "class")
                for i, w in enumerate(words):
                    if i < len(pwords):
                        nm = pnames[i] if w == pwords[i] else self.rename_method(pnames[i], cls)
                        if w != pwords[i]:
                            self.pc_names.setdefault(w, (nm, "class"))
                            slots += 1
                    else:
                        nm = f"{cls}::vfunc_{i}"
                        self.pc_names.setdefault(w, (nm, "class"))
                        slots += 1
                    names.append(nm)
                self.pc_vtables[d.address] = (st, words, names, gi, cls)
            todo = rest
        report(f"PC-only classes: {named_classes}; vtable slots named from their parents: {slots}")

    def stage_order(self, spg, ppg, maxgap=8):
        """Gap filling by address order: functions of one source file stay in source order on both platforms. A run
        of unmatched PC functions between two matched ones pairs with the unmatched Switch functions between their
        partners, when both runs have the same length and every pair passes the shape and argument-count checks."""
        import bisect

        known = self.pairs()
        known_sw = set(known.values())
        sw_starts = spg.starts
        anchors = [(pa, known[pa]) for pa in ppg.starts if pa in known]
        added = rejected = 0
        for (a, a2), (b, b2) in zip(anchors, anchors[1:]):
            if not a2 < b2:
                continue
            i0, i1 = ppg.starts.index(a) + 1, ppg.starts.index(b)
            gap_pc = [x for x in ppg.starts[i0:i1] if x not in known]
            if not gap_pc or len(gap_pc) > maxgap:
                continue
            j0, j1 = bisect.bisect_right(sw_starts, a2), bisect.bisect_left(sw_starts, b2)
            gap_sw = [y for y in sw_starts[j0:j1] if y not in known_sw]
            if len(gap_sw) != len(gap_pc):
                continue
            ok = all(not self.arity_conflict(x, y) and self.similar(ppg.funcs[x], spg.funcs[y], loose=True)
                     for x, y in zip(gap_pc, gap_sw))
            if not ok:
                rejected += 1
                continue
            for x, y in zip(gap_pc, gap_sw):
                self.vote(x, y, "order")
                added += 1
        self.report(f"Order gap-fill pairs: {added} (gaps rejected by checks: {rejected})")
        return added

    @staticmethod
    def strided_runs(positions, strides, minlen=3):
        """Maximal runs p, p+s, p+2s, ... (length >= minlen) within a set of positions, for each stride s."""
        pset = set(positions)
        out = []
        for st in strides:
            for p in positions:
                if p - st in pset or p + st not in pset:
                    continue
                run = [p]
                while run[-1] + st in pset:
                    run.append(run[-1] + st)
                if len(run) >= minlen:
                    out.append(run)
        return out

    def pointer_tables(self, spg, ppg):
        """Arrays of 3+ function pointers, plain or inside structs (any fixed stride): PC dwords in .rdata/.data,
        Switch relocated qwords."""
        pc, sw = self.pc, self.sw
        funcs_pc = set(ppg.starts)
        pos = []
        for lo, hi in (pc.rdata, pc.data):
            b = pc.img[lo - pc.base : hi - pc.base]
            for o in range(0, len(b) - 3, 4):
                if int.from_bytes(b[o : o + 4], "little") in funcs_pc:
                    pos.append(lo + o)
        pc_tables = [(r[0], [pc.u32(x) for x in r]) for r in self.strided_runs(pos, range(4, 68, 4))]
        funcs_sw = set(spg.starts)
        # Vtables have their own stage; inside them, strided runs only produce misaligned guesses.
        vt_ranges = sorted((s_.address, s_.address + s_.size) for s_ in sw.symbols
                           if s_.kind == "OBJECT" and s_.mangled.startswith("_ZTV"))
        vt_starts = [r[0] for r in vt_ranges]
        import bisect

        def in_vtable(a):
            i = bisect.bisect_right(vt_starts, a) - 1
            return i >= 0 and a < vt_ranges[i][1]

        spos = sorted(r for r, (v, imp) in sw.reloc.items() if v is not None and v in funcs_sw and not in_vtable(r))
        sw_tables = [(r[0], [sw.reloc[x][0] for x in r]) for r in self.strided_runs(spos, range(8, 136, 8))]
        return pc_tables, sw_tables

    def stage_tables(self, spg, ppg):
        """Function-pointer tables (script opcode handlers, state machines): where known pairs sit at a consistent
        index offset between a PC table and a Switch table, pair the other entries by index."""
        pc_tables, sw_tables = self.pointer_tables(spg, ppg)
        where = collections.defaultdict(list)  # sw func -> [(table no, index)]
        for t, (_, entries) in enumerate(sw_tables):
            for j, y in enumerate(entries):
                where[y].append((t, j))
        known = self.pairs()
        added = rejected = tables = 0
        for pstart, entries in pc_tables:
            votes = collections.Counter()
            for i, x in enumerate(entries):
                if x in known:
                    for t, j in where.get(known[x], ()):
                        votes[(t, j - i)] += 1
            if not votes:
                continue
            (t, off), n = votes.most_common(1)[0]
            knowns = sum(1 for x in entries if x in known)
            if n < 2 or n < 0.8 * knowns:
                continue
            sw_entries = sw_tables[t][1]
            contradict = sum(1 for i, x in enumerate(entries) if x in known and 0 <= i + off < len(sw_entries)
                             and sw_entries[i + off] != known[x])
            if contradict:
                continue
            tables += 1
            sw_entries = sw_tables[t][1]
            for i, x in enumerate(entries):
                j = i + off
                if x in known or not 0 <= j < len(sw_entries):
                    continue
                y = sw_entries[j]
                if self.arity_conflict(x, y):
                    rejected += 1
                    continue
                self.vote(x, y, "table")
                known[x] = y
                added += 1
        self.report(f"Pointer tables: PC {len(pc_tables)}, Switch {len(sw_tables)}; aligned {tables}; pairs {added}"
                    f" (arity-rejected {rejected})")
        return added

    def stage_data(self, spg, ppg):
        """Globals: a PC data address referenced by matched functions takes the Switch object that their Switch
        partners reference most consistently (singletons, tables, constants)."""
        import bisect

        sw = self.sw
        objs = sorted((s.address, s.size, s.name) for s in sw.symbols if s.kind == "OBJECT" and s.size > 0)
        starts = [o[0] for o in objs]

        def sw_obj(r):
            i = bisect.bisect_right(starts, r) - 1
            if i >= 0 and r < objs[i][0] + objs[i][1]:
                return objs[i]
            return None

        votes = collections.defaultdict(collections.Counter)
        seen = collections.Counter()
        for pa, sa in self.pairs().items():
            pf, sf = ppg.funcs.get(pa), spg.funcs.get(sa)
            if pf is None or sf is None:
                continue
            sw_tokens = set()
            for r in sf.refs:
                o = sw_obj(r)
                if o and not o[2].startswith(("{vtable", "{typeinfo")) and not o[2].endswith("::DTI"):
                    sw_tokens.add((o[2], r - o[0], o[0]))
            for d in pf.refs:
                if d in self.data_names or analysis.is_string(self.pc.img, d - self.pc.base):
                    continue
                writable = self.pc.data[0] <= d < self.pc.data[1]
                seen[d] += 1
                for t in sw_tokens:
                    # A zero-initialised (.bss) Switch object is written at run time, so it can't be a PC .rdata
                    # constant (a float or a jump table that happens to sit at the same place in the code).
                    if writable or not (sw.bss[0] <= t[2] < sw.bss[1]):
                        votes[d][t[:2]] += 1
        # One Switch object per PC address and the other way round, in rounds: once a singleton is placed, it no
        # longer competes at the other addresses that the same functions touch.
        taken = set()
        named = 0
        while True:
            won = collections.defaultdict(list)
            for d, c in votes.items():
                if d in self.data_names:
                    continue
                ranked = [(t, n) for t, n in c.most_common() if t not in taken][:2]
                if not ranked:
                    continue
                (tok, n), rest = ranked[0], ranked[1:]
                if os.environ.get("DATA_DEBUG") and (os.environ["DATA_DEBUG"] in tok[0] or os.environ["DATA_DEBUG"] == f"{d:#x}"):
                    self.report(f"  data vote {d:#x}: {ranked} seen {seen[d]}")
                # A clear majority over the runner-up; or, when nearly every matched function agrees, a smaller one
                # (objects that are always used together, like MtMath::mTrandom and mTrandomF).
                if n >= 2 and n >= 0.6 * seen[d] and (not rest or rest[0][1] * 2 < n
                                                      or (n >= 0.9 * seen[d] and rest[0][1] * 1.25 < n)):
                    won[tok].append((n, d))
            new = 0
            for (name, off), ds in won.items():
                ds.sort(reverse=True)
                if len(ds) > 1 and ds[1][0] * 2 >= ds[0][0]:
                    continue  # one Switch object, several PC addresses: no clear winner
                self.data_names[ds[0][1]] = (name if off == 0 else f"{name}+{off:#x}", "data")
                taken.add((name, off))
                new += 1
            named += new
            if not new:
                break
        self.report(f"Data globals named from Switch objects: {named}")

    def stage_fid(self, path):
        """Names from Ghidra's Function ID (MSVC 2012 runtime signatures), exported by ExportFunctionNames.java."""
        n = 0
        for line in open(path, encoding="utf8"):
            if line.startswith("#"):
                continue
            p = line.rstrip("\n").split("\t")
            if len(p) >= 5 and "Library Function" in p[4]:
                self.pc_names.setdefault(int(p[0], 16), (p[3], "fid"))
                n += 1
        self.report(f"Function ID (Ghidra) library names: {n}")

    def stage_imports(self):
        pc = self.pc
        imports = pc.imports()
        for slot, (dll, name) in imports.items():
            self.data_names[slot] = (f"__imp_{name}", "import")
        thunks = pc.import_thunks(imports)
        for a, (dll, name) in thunks.items():
            self.pc_names[a] = (name, "import")
        self.report(f"Imports: {len(imports)} IAT slots; thunks: {len(thunks)}")

    def order_overloads(self, slots, words):
        """MSVC groups overloaded virtuals and reverses their order; Clang keeps declaration order. For each run of
        same-named slots, keep the order whose argument counts fit the PC functions better (ties: reversed)."""
        out = list(slots)
        i = 0
        while i < len(out):
            j = i
            name = analysis.short_name(out[i].name)
            while j + 1 < len(out) and analysis.short_name(out[j + 1].name) == name:
                j += 1
            if j > i:
                run = out[i : j + 1]

                def score(order):
                    return sum(analysis.arity_ok_popped(self.pc.popped_bytes(w), f.name) is True
                               for w, f in zip(words[i : j + 1], order))

                rev = run[::-1]
                if score(rev) >= score(run):
                    out[i : j + 1] = rev
                    self.overloads_reversed += 1
                self.overload_runs += 1
            i = j + 1
        return out

    # ---- stage 3: strings --------------------------------------------------------------------------------------

    def tokens(self, spg, ppg):
        """Per function: its strings plus the matched data objects (DTIs, vtables) it references."""
        sw_tok = {}
        for f in spg.funcs.values():
            sw_tok[f.address] = set(f.strings) | {("data", r) for r in f.refs if r in self._sw_data}
        pc_tok = {}
        for f in ppg.funcs.values():
            pc_tok[f.address] = set(f.strings) | {("data", self.data_pairs[r]) for r in f.refs if r in self.data_pairs}
        return sw_tok, pc_tok

    def stage_strings(self, spg, ppg):
        report = self.report
        self._sw_data = set(self.data_pairs.values())
        sw_tok, pc_tok = self.tokens(spg, ppg)
        sw_by_str = collections.defaultdict(set)
        for a, toks in sw_tok.items():
            for s in toks:
                sw_by_str[s].add(a)
        pc_by_str = collections.defaultdict(set)
        for a, toks in pc_tok.items():
            for s in toks:
                pc_by_str[s].add(a)
        proposals = collections.defaultdict(collections.Counter)
        for s, pcs in pc_by_str.items():
            if not isinstance(s, str):
                continue  # a data object alone is ambiguous (ctor vs dtor both write the vtable); sets only
            sws = sw_by_str.get(s)
            if sws and len(pcs) == 1 and len(sws) == 1:
                proposals[next(iter(pcs))][next(iter(sws))] += 1
        # Whole string sets, for functions whose strings are each shared but whose combination is unique.
        sw_sets = collections.defaultdict(list)
        for a, toks in sw_tok.items():
            if len(toks) >= 2:
                sw_sets[frozenset(toks)].append(a)
        pc_sets = collections.Counter(frozenset(t) for t in pc_tok.values() if len(t) >= 2)
        for a, toks in pc_tok.items():
            # Data objects only strengthen a set that has a string: newInstance (inlined ctor) and the
            # destructor reference the same vtable and DTI, so a data-only set can't tell them apart.
            if len(toks) >= 2 and any(isinstance(t, str) for t in toks):
                k = frozenset(toks)
                if pc_sets[k] == 1 and len(sw_sets.get(k, [])) == 1:
                    proposals[a][sw_sets[k][0]] += 1
        added = 0
        sw_claims = collections.Counter(sa for c in proposals.values() for sa in c)
        for pa, c in proposals.items():
            if len(c) != 1:
                continue  # strings point at different Switch functions (inlining differences): skip
            if sw_claims[next(iter(c))] != 1:
                continue  # several PC functions claim the same Switch function: skip
            sa = next(iter(c))
            self._checked_vote(pa, sa, "string", c[sa])
            added += 1
        report(f"String pairs proposed: {added}")

    def _checked_vote(self, pa, sa, method, n=1):
        if self.arity_conflict(pa, sa):
            self.check[(method, "arity-rejected")] += 1
            return
        prev = self.best(pa)
        if prev and PRIORITY[prev[1]] > PRIORITY[method]:
            self.check[(method, "agree" if prev[0] == sa else "disagree")] += 1
            return
        self.vote(pa, sa, method, n)

    # ---- stage 4: call graph -----------------------------------------------------------------------------------

    @staticmethod
    def align(a, b, known, known_sw=frozenset()):
        """Pairs up two call lists. Already-known pairs are anchors; between anchors, equal-length runs pair up."""
        anchors = []
        j0 = 0
        for i, x in enumerate(a):
            y = known.get(x)
            if y is None:
                continue
            for j in range(j0, len(b)):
                if b[j] == y:
                    anchors.append((i, j))
                    j0 = j + 1
                    break
        out = []
        prev = (-1, -1)
        for nxt in anchors + [(len(a), len(b))]:
            seg_a = a[prev[0] + 1 : nxt[0]]
            seg_b = b[prev[1] + 1 : nxt[1]]
            # A known function inside a run means the run is misaligned (inlining, platform code): skip it.
            if (len(seg_a) == len(seg_b) and len(seg_a) <= SEGMAX
                    and not any(x in known for x in seg_a) and not any(y in known_sw for y in seg_b)):
                out.extend(zip(seg_a, seg_b))
            prev = nxt
        return out

    @staticmethod
    def similar(pf, sf, loose=False):
        """Rough shape check between an x86 and an ARM64 function: call count, strings and size."""
        a, b = len(pf.calls), len(sf.calls)
        if abs(a - b) > (4 if loose else 2) + max(a, b) // 2:
            return False
        if bool(pf.strings) != bool(sf.strings) or (pf.strings and not pf.strings & sf.strings):
            return False
        ratio = (pf.end - pf.address) / max(4, sf.end - sf.address)
        return 0.25 <= ratio <= 4

    def stage_calls(self, spg, ppg, rounds=30):
        report = self.report
        self._pc_callers = collections.defaultdict(set)
        for f in ppg.funcs.values():
            for c in f.calls:
                self._pc_callers[c].add(f.address)
        self._sw_callers = collections.defaultdict(set)
        for f in spg.funcs.values():
            for c in f.calls:
                self._sw_callers[c].add(f.address)
        # Very common callees (asserts, allocators, singletons, imports) differ by platform and knock call lists
        # out of step; leave them out of alignment unless they are already matched.
        noise = int(os.environ.get("NOISE", "1000000"))  # off by default: it did not help in hold-out tests
        self._pc_noise = {c for c, v in self._pc_callers.items() if len(v) > noise}
        self._sw_noise = {c for c, v in self._sw_callers.items() if len(v) > noise} | set(self._plt)
        total = 0
        for r in range(rounds):
            known = self.pairs()
            known_sw = set(known.values())
            proposals = collections.defaultdict(collections.Counter)
            kinds = collections.defaultdict(set)
            for pa, sa in known.items():
                pf, sf = ppg.funcs.get(pa), spg.funcs.get(sa)
                if pf is None or sf is None or not pf.calls or not sf.calls:
                    continue
                ca = [c for c in pf.calls if c in known or c not in self._pc_noise]
                cb = [c for c in sf.calls if c in known_sw or c not in self._sw_noise]
                for x, y in self.align(ca, cb, known, known_sw):
                    if x in ppg.funcs and y in spg.funcs:
                        proposals[x][y] += 1
                        kinds[x].add("callee")
            # Callers: a matched function with exactly one unmatched caller on each side.
            for pa, sa in known.items():
                pc_callers = {c for c in self._pc_callers.get(pa, ()) if c not in known}
                sw_callers = {c for c in self._sw_callers.get(sa, ()) if c not in known_sw}
                if len(pc_callers) == 1 and len(sw_callers) == 1:
                    x = next(iter(pc_callers))
                    proposals[x][next(iter(sw_callers))] += 1
                    kinds[x].add("caller")
            new = 0
            claims = collections.Counter(c.most_common(1)[0][0] for c in proposals.values())
            for pa, c in proposals.items():
                (sa, n), *rest = c.most_common(2)
                if n == 1 and claims[sa] > 1:
                    continue  # one weak vote, and another PC function wants the same Switch function
                if rest and rest[0][1] * 2 >= n:
                    continue  # no clear winner
                if (n == 1 or SIMILAR_ALL) and not self.similar(ppg.funcs[pa], spg.funcs[sa]):
                    continue  # a single vote must also look alike
                if self.arity_conflict(pa, sa):
                    self.check[("call", "arity-rejected")] += 1
                    continue
                prev = self.best(pa)
                if prev is not None:
                    if prev[1] != "call":
                        self.check[("call", "agree" if prev[0] == sa else "disagree")] += 1
                    continue
                self.vote(pa, sa, "call", n)
                self.call_meta[pa] = (n, "+".join(sorted(kinds[pa])), sum(1 for c in proposals.values() if sa in c))
                new += 1
            total += new
            report(f"  call round {r + 1}: +{new}")
            if new == 0:
                break
        report(f"Call-graph pairs: {total}")


    # ---- stage 5: call-graph neighbourhoods and class layout ------------------------------------------------

    def _pc_nbrs(self, x, known):
        """A PC function's matched callers and callees, as Switch addresses."""
        out = {("callee", known[c]) for c in self.ppg.funcs[x].calls if c in known}
        out |= {("caller", known[c]) for c in self._pc_callers.get(x, ()) if c in known}
        return out

    def _sw_nbrs(self, spg, y, known_sw):
        out = {("callee", c) for c in spg.funcs[y].calls if c in known_sw}
        out |= {("caller", c) for c in self._sw_callers.get(y, ()) if c in known_sw}
        return out

    def _nbr_weight(self, spg, kind, s):
        """Rare neighbours say more than ones that everything calls (allocators, asserts, singletons)."""
        deg = len(self._sw_callers.get(s, ())) if kind == "callee" else len(spg.funcs[s].calls) if s in spg.funcs else 1
        return 1 / math.log2(2 + deg)

    def stage_graph(self, spg, ppg, min_shared=2):
        """An unmatched PC function pairs with the unmatched Switch function that shares the most matched callers
        and callees with it, in any order (unlike the call stage, an inlined or extra call doesn't throw it off).
        Needs 2+ shared neighbours, a clear margin over the runner-up, no other PC function wanting the same Switch
        function, and the shape and argument-count checks."""
        known = self.pairs()
        known_sw = set(known.values())
        sw_nbrs = {}
        best = {}
        for x in ppg.starts:
            if x in known or x in self.pc_names:
                continue
            nx = self._pc_nbrs(x, known)
            if len(nx) < min_shared:
                continue
            pool = collections.Counter()
            for kind, s in nx:
                src = self._sw_callers.get(s, ()) if kind == "callee" else (spg.funcs[s].calls if s in spg.funcs else ())
                if len(src) > 200:
                    continue
                for y in set(src):
                    if y not in known_sw and y in spg.funcs:
                        pool[y] += 1
            scored = []
            for y, n in pool.items():
                if n < min_shared:
                    continue
                if y not in sw_nbrs:
                    sw_nbrs[y] = self._sw_nbrs(spg, y, known_sw)
                shared = nx & sw_nbrs[y]
                if len(shared) < min_shared:
                    continue
                score = sum(self._nbr_weight(spg, k, s) for k, s in shared)
                union = sum(self._nbr_weight(spg, k, s) for k, s in nx | sw_nbrs[y])
                scored.append((score / union, score, len(shared), y))
            if not scored:
                continue
            scored.sort(reverse=True)
            top = scored[0]
            if top[0] < 0.25 or (len(scored) > 1 and scored[1][0] * 1.5 > top[0]):
                continue
            best[x] = top
        claims = collections.defaultdict(list)
        for x, top in best.items():
            claims[top[3]].append((top[0], x))
        known_idx = [i for i, a in enumerate(ppg.starts) if a in known]
        pos = {a: i for i, a in enumerate(ppg.starts)}
        added = 0
        for y, xs in claims.items():
            xs.sort(reverse=True)
            if len(xs) > 1 and xs[1][0] * 1.5 > xs[0][0]:
                continue
            x = xs[0][1]
            if self.out_of_layout(x, y, ppg, known, known_idx, pos):
                self.check[("graph", "layout-rejected")] += 1
                continue
            if self.arity_conflict(x, y):
                self.check[("graph", "arity-rejected")] += 1
                continue
            if not self.similar(ppg.funcs[x], spg.funcs[y], loose=True):
                self.check[("graph", "shape-rejected")] += 1
                continue
            self.vote(x, y, "graph", best[x][2])
            added += 1
        self.report(f"Graph-neighbourhood pairs: {added}")
        return added

    def out_of_layout(self, x, y, ppg, known, known_idx, pos):
        """True when x's matched neighbours on both sides are methods of y's class and y's name doesn't sort
        between theirs (see stage_layout)."""
        import bisect

        c, meth = split_method(self.sw_name.get(y, ""))
        k = layout_key(c, meth)
        if not k:
            return False
        i = bisect.bisect_left(known_idx, pos[x])
        if i == 0 or i == len(known_idx):
            return False
        keys = []
        for a in (ppg.starts[known_idx[i - 1]], ppg.starts[known_idx[i]]):
            c2, m2 = split_method(self.sw_name.get(known[a], ""))
            if c2 != c:
                return False
            keys.append(layout_key(c2, m2))
        if not all(keys) or keys[0] > keys[1]:
            return False
        return not keys[0] <= k <= keys[1]

    def stage_layout(self, spg, ppg, maxgap=12):
        """A gap between two matched methods of one class, in decorated-name order, holds unmatched methods of that
        class whose names sort between theirs. Equal counts pair up in order when every pair passes the checks;
        otherwise a pair needs the most shared matched callers/callees of the candidates, by a clear margin."""
        known = self.pairs()
        known_sw = set(known.values())
        by_cls = collections.defaultdict(list)
        for sa in spg.funcs:
            if sa in known_sw or sa not in self.sw_name:
                continue
            c, meth = split_method(self.sw_name[sa])
            k = layout_key(c, meth)
            if k:
                by_cls[c].append((k, sa))
        for v in by_cls.values():
            v.sort()
        keyed = []
        for i, pa in enumerate(ppg.starts):
            if pa in known and known[pa] in self.sw_name:
                c, meth = split_method(self.sw_name[known[pa]])
                keyed.append((i, c, layout_key(c, meth)))
        sw_nbrs = {}

        def evidence(x, y):
            if y not in sw_nbrs:
                sw_nbrs[y] = self._sw_nbrs(spg, y, known_sw)
            return len(self._pc_nbrs(x, known) & sw_nbrs[y])

        def ok(x, y):
            return not self.arity_conflict(x, y) and self.similar(ppg.funcs[x], spg.funcs[y], loose=True)

        added = exact = by_evidence = 0
        claimed = set()
        for (i, c1, k1), (j, c2, k2) in zip(keyed, keyed[1:]):
            if j - i < 2 or j - i - 1 > maxgap or not c1 or c1 != c2 or not k1 or not k2 or k1 > k2:
                continue
            gap = [x for x in ppg.starts[i + 1 : j] if x not in self.pc_names]
            if not gap:
                continue
            cands = [sa for k, sa in by_cls[c1] if k1 <= k <= k2 and sa not in claimed]
            if not cands:
                continue
            pairs = []
            if len(cands) == len(gap) and all(ok(x, y) for x, y in zip(gap, cands)):
                pairs = list(zip(gap, cands))
                exact += len(pairs)
            else:
                # Each PC function in the gap takes the candidate with the most shared neighbours, if that is
                # unique and keeps the gap in order.
                last = -1
                for x in gap:
                    sc = sorted(((evidence(x, y), n, y) for n, y in enumerate(cands) if ok(x, y)), reverse=True)
                    if not sc or sc[0][0] < 1 or (len(sc) > 1 and sc[1][0] == sc[0][0]) or sc[0][1] <= last:
                        continue
                    last = sc[0][1]
                    pairs.append((x, sc[0][2]))
                by_evidence += len(pairs)
            for x, y in pairs:
                self.vote(x, y, "layout")
                claimed.add(y)
                added += 1
        self.report(f"Layout gap-fill pairs: {added} (equal counts {exact}, by shared neighbours {by_evidence})")
        return added


def load_overrides(path):
    """re0hd.overrides.txt: address<TAB>name[<TAB># note]. Blank lines and # comments are skipped."""
    out = {}
    if not os.path.exists(path):
        return out
    for n, line in enumerate(open(path, encoding="utf8"), 1):
        line = line.rstrip("\n")
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        parts = line.split("\t")
        if len(parts) < 2 or not parts[1].strip():
            raise ValueError(f"{path}:{n}: expected address<TAB>name")
        out[int(parts[0], 16)] = parts[1].strip()
    return out


def load_pc_program(pc, cache_dir, extra):
    h = hashlib.md5(pc.img).hexdigest()
    path = os.path.join(cache_dir, f"pcprog-{h}.pickle")
    if os.path.exists(path):
        return pickle.load(open(path, "rb"))
    prog = analysis.analyze_pc(pc, extra)
    pickle.dump(prog, open(path, "wb"))
    return prog


def main():
    sw_path, pc_path, out_dir = sys.argv[1:4]
    repo = sys.argv[4] if len(sys.argv) > 4 else None
    os.makedirs(out_dir, exist_ok=True)
    log = open(os.path.join(out_dir, "report.txt"), "w", encoding="utf8")

    def report(*a):
        print(*a, flush=True)
        print(*a, file=log)

    sw = SwitchBinary(sw_path)
    pc = PcBinary(pc_path)
    m = Matcher(sw, pc, report)
    m.stage_dti_vtable()
    m.stage_imports()
    if os.environ.get("GHIDRA_FUNCTIONS"):
        m.stage_fid(os.environ["GHIDRA_FUNCTIONS"])

    # Hold-out evaluation: hide a share of the vtable pairs, then see what the later stages say about them.
    holdout = float(os.environ.get("HOLDOUT", "0"))
    truth = {}
    if holdout:
        import random

        rnd = random.Random(1)
        for pa in list(m.votes):
            b = m.best(pa)
            if b and b[1] == "vtable" and len(m.votes[pa]) == 1 and rnd.random() < holdout:
                truth[pa] = b[0]
                del m.votes[pa]
        report(f"Hold-out: hid {len(truth)} vtable pairs")

    spg = analysis.analyze_switch(sw)
    plt = analysis.plt_names(sw, spg)
    cache = os.path.join(os.path.dirname(os.path.abspath(out_dir)), "cache")
    os.makedirs(cache, exist_ok=True)
    ppg = load_pc_program(pc, cache, extra=list(m.votes) + list(truth))
    report(f"Functions: Switch {len(spg.starts)}, PC {len(ppg.starts)}")

    m.ppg = ppg
    overrides = load_overrides(os.environ.get("OVERRIDES", os.path.join(os.path.dirname(os.path.abspath(__file__)), "re0hd.overrides.txt")))
    sw_func = collections.defaultdict(set)
    for s_ in sw.symbols:
        if s_.kind == "FUNC":
            sw_func[s_.name].add(s_.address)
    anchors = 0
    for pa, nm in overrides.items():
        if nm == "-":
            m.votes.pop(pa, None)
        elif pc.in_text(pa) and len(sw_func.get(nm, ())) == 1:
            m.votes.pop(pa, None)
            m.vote(pa, next(iter(sw_func[nm])), "manual")
            anchors += 1
    report(f"Overrides: {len(overrides)} ({anchors} anchor Switch functions)")
    arity = collections.Counter()
    for pa in list(m.votes):
        b = m.best(pa)
        pf = ppg.funcs.get(pa)
        if b and pf:
            r = analysis.arity_ok(pf, m.sw_name.get(b[0], ""))
            arity[(b[1], {True: "ok", False: "MISMATCH", None: "n/a"}[r])] += 1
    for k, n in sorted(arity.items()):
        report(f"Arity check of {k[0]} pairs: {k[1]} {n}")
    m.stage_strings(spg, ppg)
    m._plt = plt
    m.stage_calls(spg, ppg)
    for _ in range(4):
        if not m.stage_tables(spg, ppg):
            break
        m.stage_calls(spg, ppg)
    for _ in range(5):
        if not m.stage_order(spg, ppg):
            break
        m.stage_calls(spg, ppg)
    if os.environ.get("NO_GRAPH", "0") != "1":
        for _ in range(10):
            n = m.stage_graph(spg, ppg) + m.stage_layout(spg, ppg)
            if not n:
                break
            m.stage_calls(spg, ppg)
    m.stage_data(spg, ppg)
    for (method, verdict), n in sorted(m.check.items()):
        report(f"Check {method}: {verdict} {n}")
    arity = collections.Counter()
    for pa in list(m.votes):
        b = m.best(pa)
        pf = ppg.funcs.get(pa)
        if b and pf and b[1] in ("string", "call", "order", "table", "graph", "layout"):
            r = analysis.arity_ok(pf, m.sw_name.get(b[0], ""))
            arity[(b[1], {True: "ok", False: "MISMATCH", None: "n/a"}[r])] += 1
    for k, n in sorted(arity.items()):
        report(f"Arity check of final {k[0]} pairs: {k[1]} {n}")
    if os.environ.get("SHOW_MISMATCH"):
        for pa in list(m.votes):
            b = m.best(pa)
            pf = ppg.funcs.get(pa)
            if b and pf and b[1] == os.environ["SHOW_MISMATCH"]:
                nm = m.sw_name.get(b[0], "")
                if analysis.arity_ok(pf, nm) is False:
                    report(f"  MISMATCH {pa:#x} pops {max(pf.rets)}: {nm}")
    if truth:
        res = collections.Counter()
        for pa, sa in truth.items():
            b = m.best(pa)
            res[(b[1], "right" if b[0] == sa else "wrong") if b else ("-", "unmatched")] += 1
        for k, n in sorted(res.items()):
            report(f"Hold-out {k[0]}: {k[1]} {n}")
        buckets = collections.Counter()
        for pa, sa in truth.items():
            b = m.best(pa)
            if b and b[1] == "call":
                n, kind, claims = m.call_meta[pa]
                buckets[(kind, min(n, 3), min(claims, 2), b[0] == sa)] += 1
        for k, n in sorted(buckets.items()):
            report(f"  call bucket kind={k[0]} votes={k[1]} claims={k[2]} {'right' if k[3] else 'WRONG'}: {n}")
        swn = {}
        for s_ in sw.symbols:
            if s_.kind == "FUNC":
                swn.setdefault(s_.address, s_.name)
        for pa, sa in truth.items():
            b = m.best(pa)
            if b and b[0] != sa:
                pf = ppg.funcs.get(pa)
                report(f"  WRONG {b[1]} {pa:#x}: truth {swn.get(sa)}  got {swn.get(b[0])}  pc strings {sorted(map(str, pf.strings))[:3] if pf else '?'}")
        return

    # Names: the Switch symbol at the paired address (or the PLT import it stubs for).
    sw_name = {}
    for s in sw.symbols:
        if s.kind == "FUNC":
            sw_name.setdefault(s.address, s.name)
    sw_name.update({a: n for a, n in plt.items() if a not in sw_name})
    rows = {}
    for pa in m.votes:
        sa, method = m.best(pa)
        names = {sw_name.get(s) for (s, _), _ in m.votes[pa].items()} - {None}
        nm = sw_name.get(sa)
        if nm is None:
            continue
        conf = "high"
        if method in ("call", "order", "graph", "layout"):
            verified = analysis.arity_ok(ppg.funcs[pa], nm) if pa in ppg.funcs else None
            if (method in ("order", "layout") or (method == "call" and m.call_meta.get(pa, (2,))[0] < 2)
                    or (method == "graph" and max(m.votes[pa].values()) < 3)) and verified is not True:
                conf = "medium"
        rows[pa] = (f"{method}/{conf}", len(names), nm, sorted(names - {nm}))
    for a, (nm, method) in m.data_names.items():
        rows.setdefault(a, (f"{method}/high", 1, nm, []))
    for a, (nm, method) in m.pc_names.items():
        rows.setdefault(a, (f"{method}/high" if method in ("import", "fid") else f"{method}/medium", 1, nm, []))
    for a, nm in overrides.items():
        if nm == "-":
            rows.pop(a, None)
        else:
            rows[a] = ("manual/high", 1, nm, [])
    by_method = collections.Counter(v[0] for a, v in rows.items() if pc.in_text(a))
    if repo:
        tags = []
        for root, _, files in os.walk(os.path.join(repo, "src", "loader", "src")):
            for fn in files:
                if fn.endswith((".h", ".hpp")):
                    text = open(os.path.join(root, fn), encoding="utf8", errors="replace").read()
                    for t in re.finditer(r"@address\s+(?:vtable\s+)?(0x[0-9A-Fa-f]+)[^\n]*\n(?:\s*///[^\n]*\n)*\s*([^\n;{]+)", text):
                        tags.append((int(t.group(1), 16), t.group(2).strip(), fn))
        for a, decl, fn in tags:
            got = rows.get(a)
            report(f"Loader tag {a:#x} {fn}: {decl}  <->  {got[2] if got else '(unmatched)'}")
    report(f"Named PC functions: {sum(by_method.values())} of {len(ppg.starts)}  ({dict(by_method)})")
    report(f"Named PC data: {sum(1 for a in rows if not pc.in_text(a))}")

    with open(os.path.join(out_dir, "re0hd.symbols.txt"), "w", encoding="utf8") as f:
        i = pc.img.find(b"RSDS")
        guid = uuid.UUID(bytes_le=pc.img[i + 4 : i + 20])
        age = struct.unpack_from("<I", pc.img, i + 20)[0]
        f.write("# re0hd.exe, Steam, Jan 28 2025 build: names matched from the Switch build's symbols (tools/symbols)\n")
        f.write(f"# PDB {str(guid).upper()} age {age}; image base 0x400000; file MD5 49d28a3e953d15e37d9aa0963872be4d (as shipped)\n")
        f.write("# Generated by match.py, with re0hd.overrides.txt on top; don't edit by hand.\n")
        f.write("# method: manual, dti, vtable, string, call, table, order, graph, layout, class (PC-only MT class), data, import, fid\n")
        f.write("# candidates: how many names were proposed; identical functions merged by the linker list up to 5 others\n")
        f.write("# address\tmethod/confidence\tcandidates\tname[\t| alternative ...]\n")
        for a in sorted(rows):
            method, n, nm, alts = rows[a]
            f.write(f"{a:#010x}\t{method}\t{n}\t{nm}" + "".join(f"\t| {x}" for x in alts[:5]) + "\n")
    log.close()


if __name__ == "__main__":
    main()
