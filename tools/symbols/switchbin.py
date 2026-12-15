"""Loads the Switch build's main NSO: memory image, relocations, dynamic symbols and the MT DTI table."""

import struct
from dataclasses import dataclass

import cpp_demangle
from capstone import CS_ARCH_ARM64, CS_MODE_ARM, Cs
from capstone.arm64 import ARM64_OP_IMM, ARM64_OP_MEM, ARM64_OP_REG

R_AARCH64_ABS64 = 257
R_AARCH64_GLOB_DAT = 1025
R_AARCH64_JUMP_SLOT = 1026
R_AARCH64_RELATIVE = 1027


@dataclass
class Symbol:
    address: int
    size: int
    kind: str  # FUNC, OBJECT, ...
    defined: bool
    mangled: str
    name: str


@dataclass
class SwitchDti:
    address: int
    name: str  # the name string the DTI was registered with
    cls: str  # the class the DTI symbol belongs to, from the symbol table
    parent: int
    size: int


class SwitchBinary:
    def __init__(self, nso_path):
        d = open(nso_path, "rb").read()
        assert d[:4] == b"NSO0"
        assert struct.unpack("<I", d[0xC:0x10])[0] & 7 == 0, "NSO must be uncompressed"
        segs = [struct.unpack("<III", d[0x10 + i * 0x10 : 0x1C + i * 0x10]) for i in range(3)]
        bss = struct.unpack("<I", d[0x3C:0x40])[0]
        self.text = (segs[0][1], segs[0][1] + segs[0][2])
        self.rodata = (segs[1][1], segs[1][1] + segs[1][2])
        self.data = (segs[2][1], segs[2][1] + segs[2][2] + bss)
        self.bss = (segs[2][1] + segs[2][2], self.data[1])  # zero-initialised, so always writable
        img = bytearray(self.data[1])
        for off, mem, size in segs:
            img[mem : mem + size] = d[off : off + size]
        self.img = bytes(img)
        self._load_dynamic()

    def u32(self, a):
        return struct.unpack_from("<I", self.img, a)[0]

    def u64(self, a):
        return struct.unpack_from("<Q", self.img, a)[0]

    def cstr(self, a):
        return self.img[a : self.img.index(b"\0", a)].decode("utf8", "replace")

    def in_text(self, a):
        return self.text[0] <= a < self.text[1]

    def _load_dynamic(self):
        mod = self.u32(4)
        assert self.img[mod : mod + 4] == b"MOD0"
        dyn = mod + struct.unpack_from("<i", self.img, mod + 4)[0]
        tags = {}
        while True:
            t, v = struct.unpack_from("<qQ", self.img, dyn)
            dyn += 16
            if t == 0:
                break
            tags.setdefault(t, v)
        symtab, strtab = tags[6], tags[5]
        nsym = self.u32(tags[4] + 4) if 4 in tags else (strtab - symtab) // 24
        self.symbols = []
        sym_index = []
        for k in range(nsym):
            n, info, _, shn, val, size = struct.unpack_from("<IBBHQQ", self.img, symtab + 24 * k)
            mangled = self.cstr(strtab + n)
            kind = {1: "OBJECT", 2: "FUNC"}.get(info & 0xF, str(info & 0xF))
            name = mangled
            if mangled.startswith("_Z"):
                try:
                    name = cpp_demangle.demangle(mangled)
                except Exception:
                    pass
            s = Symbol(val, size, kind, shn != 0, mangled, name)
            sym_index.append(s)
            if s.defined and s.mangled:
                self.symbols.append(s)
        self.func_at = {}
        for s in self.symbols:
            if s.kind == "FUNC":
                self.func_at.setdefault(s.address, s)
        # Relocations: target address -> (resolved value, imported symbol or None).
        self.reloc = {}
        for rel, relsz in ((tags.get(7), tags.get(8)), (tags.get(23), tags.get(2))):
            if rel is None:
                continue
            for o in range(rel, rel + relsz, 24):
                off, info, addend = struct.unpack_from("<QQq", self.img, o)
                typ, si = info & 0xFFFFFFFF, info >> 32
                if typ == R_AARCH64_RELATIVE:
                    self.reloc[off] = (addend, None)
                elif typ in (R_AARCH64_ABS64, R_AARCH64_GLOB_DAT, R_AARCH64_JUMP_SLOT):
                    s = sym_index[si]
                    self.reloc[off] = ((s.address + addend) if s.defined else None, s)

    def pointer(self, a):
        """The value of the pointer at a, after relocation: (address or None, imported symbol or None)."""
        if a in self.reloc:
            return self.reloc[a]
        return (None, None)

    def vtables(self):
        """Yields (class name, [slot function symbols]) for each vtable's primary slots."""
        for s in self.symbols:
            if s.kind != "OBJECT" or not s.mangled.startswith("_ZTV"):
                continue
            cls = s.name[len("{vtable(") : -2] if s.name.startswith("{vtable(") else s.name
            slots = []
            a = s.address + 16
            while a < s.address + s.size:
                val, imp = self.pointer(a)
                if imp is not None and not imp.defined:
                    slots.append(Symbol(0, 0, "FUNC", False, imp.mangled, imp.name))
                elif val is not None and self.in_text(val):
                    f = self.func_at.get(val) or Symbol(val, 0, "FUNC", True, "", f"sub_{val:x}")
                    slots.append(f)
                else:
                    break
                a += 8
            yield cls, slots

    def dtis(self):
        """Finds every MtDTI constructor call and reads its name, parent and size arguments."""
        ctors = {s.address for s in self.symbols if s.kind == "FUNC" and s.mangled.startswith("_ZN5MtDTIC")}
        dti_syms = {s.address: s.name[: -len("::DTI")] for s in self.symbols if s.kind == "OBJECT" and s.name.endswith("::DTI")}
        md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
        md.detail = True
        out = {}
        t0, t1 = self.text
        for a in range(t0, t1, 4):
            w = self.u32(a)
            if w & 0xFC000000 != 0x94000000:
                continue
            imm = w & 0x3FFFFFF
            if imm & 0x2000000:
                imm -= 0x4000000
            if a + imm * 4 not in ctors:
                continue
            regs = {}
            start = max(t0, a - 0x100)
            for ins in md.disasm(self.img[start:a], start):
                ops = ins.operands
                if ins.mnemonic == "adrp" and ops[1].type == ARM64_OP_IMM:
                    regs[ops[0].reg] = ops[1].imm
                elif ins.mnemonic == "add" and len(ops) == 3 and ops[2].type == ARM64_OP_IMM and ops[1].reg in regs:
                    regs[ops[0].reg] = regs[ops[1].reg] + ops[2].imm
                elif ins.mnemonic in ("mov", "movz", "orr") and ops[-1].type == ARM64_OP_IMM:
                    regs[ops[0].reg] = ops[-1].imm
                elif ins.mnemonic == "ldr" and len(ops) == 2 and ops[1].type == ARM64_OP_MEM and ops[1].mem.base in regs and ops[1].mem.index == 0:
                    val, _ = self.pointer(regs[ops[1].mem.base] + ops[1].mem.disp)
                    if val is None:
                        regs.pop(ops[0].reg, None)
                    else:
                        regs[ops[0].reg] = val
                elif ins.mnemonic == "mov" and len(ops) == 2 and ops[1].type == ARM64_OP_REG and ops[1].reg in regs:
                    regs[ops[0].reg] = regs[ops[1].reg]
                elif ops and ops[0].type == ARM64_OP_REG:
                    regs.pop(ops[0].reg, None)
            name = lambda r: md.reg_name(r)
            vals = {name(r).replace("w", "x"): v for r, v in regs.items()}
            dti, nm = vals.get("x0"), vals.get("x1")
            if dti is None or nm is None:
                continue
            out[dti] = SwitchDti(dti, self.cstr(nm), dti_syms.get(dti, ""), vals.get("x2", 0), vals.get("x3", 0))
        return out
