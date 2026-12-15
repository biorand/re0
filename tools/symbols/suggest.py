"""Ranks Switch candidates for PC functions the matcher left unnamed, for manual review.

usage: python suggest.py <switch main.nso> <re0hd.exe (unpacked)> <symbols.txt> <pc address> [...]

Evidence: callees of the twins of the function's matched callers, callers of the twins of its matched callees,
and Switch functions between the twins of its nearest matched neighbours (source order). Each candidate is scored
on that evidence plus the argument-count check, size, call count and shared strings.
"""

import bisect
import collections
import glob
import os
import pickle
import sys

import analysis
from pcbin import PcBinary
from switchbin import SwitchBinary


def load(sw_path, pc_path, symbols_path):
    sw = SwitchBinary(sw_path)
    pc = PcBinary(pc_path)
    spg = analysis.analyze_switch(sw)
    cache = glob.glob(os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(symbols_path))), "cache", "pcprog-*.pickle"))
    ppg = pickle.load(open(cache[0], "rb")) if cache else analysis.analyze_pc(pc)
    sw_name = {}
    sw_addr = collections.defaultdict(list)
    for s in sw.symbols:
        if s.kind == "FUNC":
            sw_name.setdefault(s.address, s.name)
            sw_addr[s.name].append(s.address)
    pairs = {}
    names = {}
    for line in open(symbols_path, encoding="utf8"):
        if line.startswith("#"):
            continue
        p = line.rstrip("\n").split("\t")
        a = int(p[0], 16)
        names[a] = p[3]
        if len(sw_addr.get(p[3], [])) == 1:
            pairs[a] = sw_addr[p[3]][0]
    return sw, pc, spg, ppg, sw_name, pairs, names


def suggest(target, sw, pc, spg, ppg, sw_name, pairs, top=6):
    known_sw = set(pairs.values())
    pf = ppg.funcs.get(target)
    if pf is None:
        return None, []
    pc_callers = collections.defaultdict(set)
    for f in ppg.funcs.values():
        for c in f.calls:
            pc_callers[c].add(f.address)
    sw_callers = collections.defaultdict(set)
    for f in spg.funcs.values():
        for c in f.calls:
            sw_callers[c].add(f.address)
    score = collections.Counter()
    why = collections.defaultdict(list)
    for c in pc_callers[target]:
        if c in pairs and pairs[c] in spg.funcs:
            for y in set(spg.funcs[pairs[c]].calls):
                if y not in known_sw:
                    score[y] += 3
                    why[y].append("callee-of-caller")
    for c in set(pf.calls):
        if c in pairs:
            for y in sw_callers[pairs[c]]:
                if y not in known_sw:
                    score[y] += 3
                    why[y].append("caller-of-callee")
    i = bisect.bisect_left(ppg.starts, target)
    prev = next((ppg.starts[k] for k in range(i - 1, max(-1, i - 40), -1) if ppg.starts[k] in pairs), None)
    nxt = next((ppg.starts[k] for k in range(i + 1, min(len(ppg.starts), i + 40)) if ppg.starts[k] in pairs), None)
    if prev and nxt and pairs[prev] < pairs[nxt] and pairs[nxt] - pairs[prev] < 0x20000:
        j0 = bisect.bisect_right(spg.starts, pairs[prev])
        j1 = bisect.bisect_left(spg.starts, pairs[nxt])
        for y in spg.starts[j0:j1]:
            if y not in known_sw:
                score[y] += 2
                why[y].append("between-neighbours")
    out = []
    for y, sc in score.items():
        sf = spg.funcs[y]
        name = sw_name.get(y, f"sw_sub_{y:x}")
        ar = analysis.arity_ok(pf, name) if y in sw_name else None
        sc += {True: 3, False: -10, None: 0}[ar]
        ratio = (pf.end - pf.address) / max(4, sf.end - sf.address)
        if not 0.25 <= ratio <= 4:
            sc -= 3
        if pf.strings and sf.strings:
            sc += 5 * len(pf.strings & sf.strings)
        sc -= abs(len(pf.calls) - len(sf.calls)) // 3
        out.append((sc, name, y, ar, round(ratio, 2), sorted(set(why[y]))))
    out.sort(key=lambda t: -t[0])
    return pf, out[:top]


def main():
    sw_path, pc_path, symbols_path = sys.argv[1:4]
    sw, pc, spg, ppg, sw_name, pairs, names = load(sw_path, pc_path, symbols_path)
    for t in sys.argv[4:]:
        a = int(t, 16)
        pf, cands = suggest(a, sw, pc, spg, ppg, sw_name, pairs)
        if pf is None:
            print(f"{a:#x}: not a function start")
            continue
        callers = sorted({names.get(f.address, f"sub_{f.address:x}") for f in ppg.funcs.values() if a in f.calls})[:4]
        print(f"{a:#x}: size {pf.end - pf.address}, calls {len(pf.calls)}, pops {max(pf.rets) if pf.rets else '?'}, callers {callers}")
        for sc, name, y, ar, ratio, why in cands:
            print(f"    {sc:4d}  {name}  (sw {y:#x}, arity {ar}, size ratio {ratio}, {'+'.join(why)})")


if __name__ == "__main__":
    main()
