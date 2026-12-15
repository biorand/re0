"""Function-level analysis of both builds: function starts, direct calls (in order) and string references.

The result for each build is a Program: sorted function starts, and for each function its calls and strings.
"""

import bisect
import re
import struct
from dataclasses import dataclass, field

from capstone import CS_ARCH_ARM64, CS_ARCH_X86, CS_MODE_32, CS_MODE_ARM, Cs

HEX = re.compile(r"0x([0-9a-f]+)")


@dataclass
class Func:
    address: int
    end: int
    calls: list = field(default_factory=list)  # call targets in order (direct calls and tail jumps)
    strings: set = field(default_factory=set)  # normalized strings referenced
    refs: set = field(default_factory=set)  # data addresses referenced (Switch: adrp+add or GOT loads; PC: imm32)
    rets: set = field(default_factory=set)  # PC only: the immediates of its ret instructions (0 for a plain ret)


@dataclass
class Program:
    funcs: dict  # address -> Func
    starts: list  # sorted addresses

    def containing(self, a):
        i = bisect.bisect_right(self.starts, a) - 1
        if i < 0:
            return None
        f = self.funcs[self.starts[i]]
        return f if a < f.end else None


def normalize_string(s):
    """Source paths differ by build machine: keep the part from prog\\ or lib\\ on, with backslashes."""
    s = s.replace("/", "\\")
    for key in ("\\prog\\", "\\lib\\"):
        i = s.find(key)
        if i >= 0:
            return s[i + 1 :]
    if s.startswith(("prog\\", "lib\\")):
        return s
    return s


def is_string(img, o, limit=512):
    """A plausible C string starts at o: preceded by NUL, at least 4 printable characters, NUL-terminated."""
    if o <= 0 or o >= len(img) or img[o - 1] != 0:
        return None
    end = img.find(b"\0", o, o + limit)
    if end < 0 or end - o < 4:
        return None
    b = img[o:end]
    try:
        s = b.decode("utf8")
    except UnicodeDecodeError:
        return None
    if not all(c.isprintable() or c in "\t\r\n" for c in s):
        return None
    return s


def analyze_switch(sw):
    """Function starts come from symbols plus BL targets; bodies end at the symbol size or the next start."""
    t0, t1 = sw.text
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    sized = {}
    for s in sw.symbols:
        if s.kind == "FUNC" and sw.in_text(s.address):
            sized[s.address] = max(sized.get(s.address, 0), s.size)
    # BL targets by raw scan (every ARM64 instruction is 4-byte aligned, so this is exact for BL).
    starts = set(sized)
    words = memoryview(sw.img)[t0:t1].cast("I")
    for i, w in enumerate(words):
        if w & 0xFC000000 == 0x94000000:
            imm = w & 0x3FFFFFF
            if imm & 0x2000000:
                imm -= 0x4000000
            tgt = t0 + 4 * i + 4 * imm
            if t0 <= tgt < t1:
                starts.add(tgt)
    starts = sorted(starts)
    funcs = {}
    for k, a in enumerate(starts):
        nxt = starts[k + 1] if k + 1 < len(starts) else t1
        end = a + sized[a] if sized.get(a) else nxt
        end = min(max(end, a + 4), t1)
        funcs[a] = Func(a, end)
    ro0, ro1 = sw.rodata
    d0, d1 = sw.data
    for a in starts:
        f = funcs[a]
        regs = {}
        for addr, size, mn, ops in md.disasm_lite(sw.img[a : f.end], a):
            if mn == "adrp":
                m = HEX.search(ops)
                if m:
                    regs[ops.split(",")[0]] = int(m.group(1), 16)
            elif mn == "add":
                parts = [p.strip() for p in ops.split(",")]
                if len(parts) == 3 and parts[1] in regs and parts[2].startswith("#0x"):
                    v = regs[parts[1]] + int(parts[2][1:], 16)
                    regs[parts[0]] = v
                    if ro0 <= v < d1:
                        f.refs.add(v)
                    if ro0 <= v < ro1:
                        s = is_string(sw.img, v)
                        if s:
                            f.strings.add(normalize_string(s))
            elif mn == "ldr":
                m = re.match(r"(\w+), \[(\w+)(?:, #0x([0-9a-f]+))?\]$", ops)
                if m and m.group(2) in regs:
                    val, _ = sw.pointer(regs[m.group(2)] + int(m.group(3) or "0", 16))
                    if val is not None:
                        regs[m.group(1)] = val
                        if ro0 <= val < d1:
                            f.refs.add(val)
                    else:
                        regs.pop(m.group(1), None)
            elif mn in ("bl", "b"):
                m = HEX.search(ops)
                if m:
                    tgt = int(m.group(1), 16)
                    if mn == "bl" or not (f.address <= tgt < f.end):
                        f.calls.append(tgt)
    return Program(funcs, starts)


def plt_names(sw, prog):
    """Names for PLT stubs (adrp x16, ldr x17, [x16, #off]; ... br x17): the imported symbol of the GOT slot."""
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    out = {}
    for a in prog.starts:
        ins = list(md.disasm_lite(sw.img[a : a + 16], a))
        if len(ins) >= 2 and ins[0][2] == "adrp" and ins[0][3].startswith("x16") and ins[1][2] == "ldr":
            page = int(HEX.search(ins[0][3]).group(1), 16)
            m = re.search(r"#0x([0-9a-f]+)\]", ins[1][3])
            off = int(m.group(1), 16) if m else 0
            _, imp = sw.pointer(page + off)
            if imp is not None:
                out[a] = imp.name
    return out


def analyze_pc(pc, extra_starts=()):
    """Linear sweep of .text (skipping int3 padding); function starts are call targets, padded starts and extras."""
    t0, t1 = pc.text
    base = pc.base
    code = pc.img[t0 - base : t1 - base]
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    calls = []  # (insn address, target, is_jmp)
    imms = []  # (insn address, value)
    rets = []  # (insn address, popped bytes)
    pos = 0
    n = len(code)
    while pos < n:
        if code[pos] == 0xCC:
            pos += 1
            continue
        last = pos
        for addr, size, mn, ops in md.disasm_lite(code[pos:], t0 + pos):
            last = addr - t0 + size
            if mn == "int3":
                break
            if mn == "ret":
                rets.append((addr, int(ops, 16) if ops else 0))
                continue
            if mn == "call" or mn == "jmp":
                if ops.startswith("0x"):
                    calls.append((addr, int(ops, 16), mn == "jmp"))
                    continue
            for m in HEX.finditer(ops):
                v = int(m.group(1), 16)
                if v >= 0x400000:
                    imms.append((addr, v))
        pos = max(last, pos + 1)
    starts = {tgt for _, tgt, j in calls if not j and t0 <= tgt < t1}
    for o in range(16, len(code), 16):
        if code[o - 1] == 0xCC and code[o] != 0xCC:
            starts.add(t0 + o)
    starts.update(a for a in extra_starts if t0 <= a < t1)
    starts = sorted(starts)
    funcs = {}
    for k, a in enumerate(starts):
        nxt = starts[k + 1] if k + 1 < len(starts) else t1
        funcs[a] = Func(a, nxt)
    prog = Program(funcs, starts)
    r0, r1 = pc.rdata
    d0, d1 = pc.data
    for addr, tgt, is_jmp in calls:
        f = prog.containing(addr)
        if f is None:
            continue
        if not is_jmp:
            f.calls.append(tgt)
        elif tgt in funcs and tgt != f.address:
            f.calls.append(tgt)  # tail call
    for addr, n in rets:
        f = prog.containing(addr)
        if f is not None:
            f.rets.add(n)
    for addr, v in imms:
        if r0 <= v < r1 or d0 <= v < d1:
            f = prog.containing(addr)
            if f is None:
                continue
            f.refs.add(v)
            s = is_string(pc.img, v - base)
            if s:
                f.strings.add(normalize_string(s))
    return prog


def split_params(name):
    """The parameter list of a demangled function name, split at top-level commas; None if it can't be parsed."""
    s = name
    if s.endswith(" const"):
        s = s[: -len(" const")]
    if not s.endswith(")"):
        return None
    depth = 0
    for i in range(len(s) - 1, -1, -1):
        c = s[i]
        if c in ")>":
            depth += 1
        elif c in "(<":
            depth -= 1
            if depth == 0 and c == "(":
                inner = s[i + 1 : -1]
                break
    else:
        return None
    if inner in ("", "void"):
        return []
    out, depth, cur = [], 0, ""
    for c in inner:
        if c in "<(":
            depth += 1
        elif c in ">)":
            depth -= 1
        if c == "," and depth == 0:
            out.append(cur.strip())
            cur = ""
        else:
            cur += c
    out.append(cur.strip())
    return out


SCALARS = {"bool", "char", "signed char", "unsigned char", "short", "unsigned short", "int", "unsigned int",
           "long", "unsigned long", "float", "wchar_t", "char16_t", "char32_t"}
WIDE = {"double", "long long", "unsigned long long", "long double"}


def param_bytes(name):
    """Stack bytes an x86 build would pass for these parameters, or None when a by-value type makes it unknowable."""
    params = split_params(name)
    if params is None:
        return None
    n = 0
    for p in params:
        if p.endswith(("*", "&")) or "(*)" in p or p.endswith("const*") or p.endswith("const&"):
            n += 4
        elif p in SCALARS or p.endswith("::Type") or p.startswith("enum "):
            n += 4
        elif p in WIDE:
            n += 8
        elif p == "...":
            return None
        else:
            return None  # a class or enum by value: size unknown
    return n


def short_name(name):
    """The unqualified function name: game::chara::uEnemy46::move() const -> move."""
    params = name.rfind("(")
    head = name[:params] if params > 0 else name
    depth = 0
    for i in range(len(head) - 1, -1, -1):
        c = head[i]
        if c == ">":
            depth += 1
        elif c == "<":
            depth -= 1
        elif c == ":" and depth == 0:
            return head[i + 1 :]
    return head


def arity_ok_popped(popped, name):
    """False when an x86 function popping `popped` bytes can't be the Switch function `name`; None if unknown."""
    if popped is None:
        return None
    if "~" in short_name(name):
        return popped in (0, 4)  # direct destructor, or the scalar deleting destructor's flags
    expected = param_bytes(name)
    if expected is None or popped == 0:
        return None  # cdecl, or a member without stack arguments: can't tell
    if popped == expected:
        return True
    # A hidden return-value pointer (+4) is only plausible for functions that return something by value.
    sn = short_name(name)
    returns_value = name.endswith(") const") or sn.startswith(("get", "calc", "operator", "to", "make"))
    return popped == expected + 4 and returns_value


def arity_ok(pf, name):
    """False when the PC function's ret N contradicts the Switch name's parameters; True/None otherwise."""
    if not pf.rets:
        return None
    return arity_ok_popped(max(pf.rets), name)
