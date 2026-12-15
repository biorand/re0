"""Write re0hd.symbols.txt out for other tools.

usage: python export.py <re0hd.symbols.txt> <out dir>

  re0hd.map            MSVC linker map ("Publics by Value"): IDA (File > Load file > Parse MAP file) and most map
                       importers. Map names can't hold spaces, so they lose their parameter lists.
  re0hd.x64dbg.json    x32dbg labels: File > Import database, with re0hd.exe loaded.
  re0hd.ghidra.txt     address, kind and name, one per line, for ghidra/ImportSymbols.java.

Addresses are for the Jan 28 2025 build (image base 0x400000, no ASLR), which the header of re0hd.symbols.txt pins.
"""

import json
import os
import re
import sys

BASE = 0x400000
# section, start RVA, size, class: the build's section table
SECTIONS = [
    (1, 0x1000, 0x8AF88B, ".text", "CODE"),
    (2, 0x8B1000, 0xB8A80, ".rdata", "DATA"),
    (3, 0x96A000, 0xCB778, ".data", "DATA"),
]


def load(path):
    rows = []
    for line in open(path, encoding="utf8"):
        if line.startswith("#") or not line.strip():
            continue
        parts = line.rstrip("\n").split("\t")
        rows.append((int(parts[0], 16), parts[1], parts[3]))
    return rows


def section(addr):
    rva = addr - BASE
    for num, start, size, name, cls in SECTIONS:
        if start <= rva < start + size:
            return num, rva - start, cls
    return None


def strip_params(name):
    """game::a::B::f(int, char const*) const -> game::a::B::f; keeps template arguments, drops spaces."""
    depth = 0
    for i, ch in enumerate(name):
        if ch == "<":
            depth += 1
        elif ch == ">":
            depth -= 1
        elif ch == "(" and depth == 0 and i > 0 and not name.startswith("`"):
            name = name[:i]
            break
    return re.sub(r"\s+", "", name)


def write_map(rows, path):
    with open(path, "w", encoding="utf8", newline="\r\n") as f:
        f.write(" re0hd\n\n Timestamp is 6799d40f\n\n Preferred load address is 00400000\n\n")
        f.write(" Start         Length     Name                   Class\n")
        for num, start, size, name, cls in SECTIONS:
            f.write(f" {num:04x}:00000000 {size:08x}H {name:<23} {cls}\n")
        f.write("\n  Address         Publics by Value              Rva+Base       Lib:Object\n\n")
        for addr, method, name in rows:
            s = section(addr)
            if s is None:
                continue
            num, off, cls = s
            flag = "f" if cls == "CODE" else " "
            f.write(f" {num:04x}:{off:08x}       {strip_params(name):<40} {addr:08x} {flag}   re0hd.obj\n")


def write_x64dbg(rows, path):
    labels = [
        {"module": "re0hd.exe", "address": f"0x{addr - BASE:X}", "manual": False, "text": name}
        for addr, method, name in rows
        if section(addr)
    ]
    json.dump({"labels": labels}, open(path, "w", encoding="utf8"), indent=1)


def write_ghidra(rows, path):
    with open(path, "w", encoding="utf8") as f:
        for addr, method, name in rows:
            s = section(addr)
            if s:
                f.write(f"{addr:08x}\t{'f' if s[2] == 'CODE' else 'd'}\t{method}\t{name}\n")


def main():
    src, out = sys.argv[1:3]
    os.makedirs(out, exist_ok=True)
    rows = load(src)
    write_map(rows, os.path.join(out, "re0hd.map"))
    write_x64dbg(rows, os.path.join(out, "re0hd.x64dbg.json"))
    write_ghidra(rows, os.path.join(out, "re0hd.ghidra.txt"))
    print(f"{len(rows)} symbols -> {out}")


if __name__ == "__main__":
    main()
