"""Loads the PC build (re0hd.exe, x86, after SteamStub is removed) and finds its MT DTI table."""

import re
import struct
from dataclasses import dataclass

import pefile


@dataclass
class PcDti:
    address: int
    name: str
    parent: int
    size: int
    flags: int
    mydti_vtable: int  # vtable of the class's MyDTI (newInstance etc.), 0 if not found
    init: int  # the static initializer that constructs it


class PcBinary:
    def __init__(self, exe_path):
        self.pe = pefile.PE(exe_path, fast_load=True)
        self.base = self.pe.OPTIONAL_HEADER.ImageBase
        self.img = self.pe.get_memory_mapped_image()
        secs = {s.Name.rstrip(b"\0").decode(): s for s in self.pe.sections}
        t = secs[".text"]
        self.text = (self.base + t.VirtualAddress, self.base + t.VirtualAddress + t.Misc_VirtualSize)
        r = secs[".rdata"]
        self.rdata = (self.base + r.VirtualAddress, self.base + r.VirtualAddress + r.Misc_VirtualSize)
        d = secs[".data"]
        self.data = (self.base + d.VirtualAddress, self.base + d.VirtualAddress + d.Misc_VirtualSize)
        tb = self.img[self.text[0] - self.base : self.text[1] - self.base]
        assert tb.count(b"\xcc\xcc\xcc\xcc") > 1000, ".text looks encrypted; run Steamless first"

    def u32(self, a):
        return struct.unpack_from("<I", self.img, a - self.base)[0]

    def cstr(self, a):
        o = a - self.base
        return self.img[o : self.img.index(b"\0", o)].decode("latin1")

    def in_text(self, a):
        return self.text[0] <= a < self.text[1]

    def calls_to(self, target):
        """Addresses of `call rel32` instructions to target (byte-pattern scan, verified by the computed target)."""
        t0, t1 = self.text
        tb = self.img[t0 - self.base : t1 - self.base]
        out = []
        for m in re.finditer(b"\xe8", tb):
            a = t0 + m.start()
            if a + 5 > t1:
                break
            rel = struct.unpack_from("<i", tb, m.start() + 1)[0]
            if a + 5 + rel == target:
                out.append(a)
        return out

    def find_mtdti_ctor(self):
        """The MtDTI constructor: the call target most often preceded by `push imm32(name); mov ecx, imm32(.data)`."""
        t0, t1 = self.text
        tb = self.img[t0 - self.base : t1 - self.base]
        counts = {}
        for m in re.finditer(rb"\x68(....)\xb9(....)\xe8(....)", tb, re.S):
            name, obj, rel = struct.unpack("<IIi", m.group(1) + m.group(2) + m.group(3))
            if not (self.rdata[0] <= name < self.rdata[1] and self.data[0] <= obj < self.data[1]):
                continue
            target = t0 + m.start() + 15 + rel
            counts[target] = counts.get(target, 0) + 1
        return max(counts, key=counts.get)

    def dtis(self):
        ctor = self.find_mtdti_ctor()
        out = {}
        for call in self.calls_to(ctor):
            if self.img[call - 5 - self.base] != 0xB9:
                continue
            dti = self.u32(call - 4)
            # Walk the pushes backwards: the last push before `mov ecx` is the first argument.
            args = []
            p = call - 5
            while len(args) < 6:
                if self.img[p - 5 - self.base] == 0x68:
                    args.append(self.u32(p - 4))
                    p -= 5
                elif self.img[p - 2 - self.base] == 0x6A:
                    args.append(self.img[p - 1 - self.base])
                    p -= 2
                else:
                    break
            if len(args) < 4 or not (self.rdata[0] <= args[0] < self.rdata[1]):
                continue
            # After the call: [push atexit-dtor;] mov dword [dti], MyDTI-vftable
            vt = 0
            after = self.img[call + 5 - self.base : call + 40 - self.base]
            m = re.search(re.escape(b"\xc7\x05" + struct.pack("<I", dti)) + b"(....)", after, re.S)
            if m:
                vt = struct.unpack("<I", m.group(1))[0]
            init = p
            out[dti] = PcDti(dti, self.cstr(args[0]), args[1], args[2], args[3], vt, init)
        self.mtdti_ctor = ctor
        return out

    def getdti_functions(self, dtis):
        """Functions whose whole body is `mov eax, imm32(DTI); ret`: the classes' getDTI."""
        t0, t1 = self.text
        tb = self.img[t0 - self.base : t1 - self.base]
        out = {}
        for m in re.finditer(rb"\xb8(....)\xc3", tb, re.S):
            v = struct.unpack("<I", m.group(1))[0]
            a = t0 + m.start()
            if v in dtis and a % 16 == 0:
                out.setdefault(v, []).append(a)
        return out

    def dword_refs(self, value, section):
        """Addresses in section (an (start, end) range) that hold the dword value."""
        s0, s1 = section
        b = self.img[s0 - self.base : s1 - self.base]
        pat = struct.pack("<I", value)
        return [s0 + m.start() for m in re.finditer(re.escape(pat), b) if m.start() % 4 == 0]

    def rdata_code_refs(self):
        """Every .rdata address that .text uses as an imm32/disp32 (vtable starts, string addresses, ...)."""
        if not hasattr(self, "_rdata_refs"):
            import numpy as np

            s0, s1 = self.text
            b = np.frombuffer(self.img[s0 - self.base : s1 - self.base], dtype=np.uint8)
            vals = set()
            for k in range(4):
                n = (len(b) - k) // 4
                v = b[k : k + 4 * n].view("<u4")
                hit = v[(v >= self.rdata[0]) & (v < self.rdata[1])]
                vals.update(int(x) for x in np.unique(hit))
            self._rdata_refs = vals
            import bisect

            self._rdata_sorted = sorted(vals)
        return self._rdata_refs

    def rdata_code_refs_between(self, lo, hi):
        import bisect

        self.rdata_code_refs()
        i = bisect.bisect_left(self._rdata_sorted, lo)
        out = []
        while i < len(self._rdata_sorted) and self._rdata_sorted[i] < hi:
            out.append(self._rdata_sorted[i])
            i += 1
        return out

    XINPUT_ORDINALS = {2: "XInputGetState", 3: "XInputSetState", 4: "XInputGetCapabilities", 5: "XInputEnable",
                       6: "XInputGetDSoundAudioDeviceGuids", 7: "XInputGetBatteryInformation", 8: "XInputGetKeystroke"}

    def imports(self):
        """{IAT slot address: (dll, function name)}"""
        self.pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_IMPORT"]])
        out = {}
        for e in getattr(self.pe, "DIRECTORY_ENTRY_IMPORT", []):
            dll = e.dll.decode()
            for i in e.imports:
                if i.name:
                    name = i.name.decode()
                elif dll.lower().startswith("xinput"):
                    name = self.XINPUT_ORDINALS.get(i.ordinal, f"Ordinal_{i.ordinal}")
                else:
                    name = f"Ordinal_{i.ordinal}"
                out[i.address] = (dll, name)
        return out

    def import_thunks(self, imports):
        """Functions that are just `jmp dword ptr [IAT slot]`: {address: (dll, name)}."""
        t0, t1 = self.text
        tb = self.img[t0 - self.base : t1 - self.base]
        out = {}
        for m in re.finditer(rb"\xff\x25(....)", tb, re.S):
            slot = struct.unpack("<I", m.group(1))[0]
            a = t0 + m.start()
            if slot in imports and (a % 16 == 0 or tb[m.start() - 1] == 0xCC):
                out[a] = imports[slot]
        return out

    def popped_bytes(self, addr, limit=0x4000):
        """The largest ret immediate in the function at addr (linear scan to the first int3), or None."""
        if not hasattr(self, "_popped"):
            self._popped = {}
        if addr in self._popped:
            return self._popped[addr]
        from capstone import CS_ARCH_X86, CS_MODE_32, Cs

        md = Cs(CS_ARCH_X86, CS_MODE_32)
        best = None
        o = addr - self.base
        for _, _, mn, ops in md.disasm_lite(self.img[o : o + limit], addr):
            if mn == "int3":
                break
            if mn == "ret":
                v = int(ops, 16) if ops else 0
                best = v if best is None else max(best, v)
        self._popped[addr] = best
        return best

    def code_refs(self, value):
        """Places in .text where value appears as an imm32 (any alignment)."""
        s0, s1 = self.text
        b = self.img[s0 - self.base : s1 - self.base]
        return [s0 + m.start() for m in re.finditer(re.escape(struct.pack("<I", value)), b)]
