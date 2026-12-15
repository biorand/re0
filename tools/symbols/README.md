# re0hd.exe symbols

Names for `re0hd.exe`, the Steam build of Jan 28 2025 (image base 0x400000, no ASLR), taken from the
Nintendo Switch build: its `main` still has its symbol table (about 57,000 demangled C++ names), and both
builds are compiled from the same MT Framework source.

- `re0hd.symbols.txt`: the list, one address per line. Its header pins the build (PDB GUID and file MD5).
- `re0hd.overrides.txt`: names checked by hand. They win over the matcher, and anchor its call-graph stages.
- `match.py`: makes `re0hd.symbols.txt`. `export.py`: writes it out for other tools.

About 16,650 of the exe's 29,000 functions have a name, and 4,500 data addresses (vtables, DTIs, the
`cGameSystem<T>::m_instance` and `mpInstance` singletons, tables). What is left is mostly PC-only code (DirectInput,
XInput, keyboard and mouse, Steam, the PC options pages, the d3d9 renderer) and code the compilers inlined
differently.

## Using the names

    python export.py re0hd.symbols.txt <out dir>

- **IDA**: File > Load file > Parse MAP file, `re0hd.map`.
- **x32dbg**: with `re0hd.exe` loaded, File > Import database, `re0hd.x64dbg.json`.
- **Ghidra**: run `ghidra/ImportSymbols.java` (Script Manager, category BioRand) and pick `re0hd.ghidra.txt`.
  Functions get their namespaces and the full Switch signature as a plate comment.

There is no PDB: nothing here writes one. Map names lose their parameter lists (a map can't hold spaces).

## How a name is found

The `method` column says which stage named an address; `call`, `order`, `graph` and `layout` names carry `medium`
confidence unless the PC function's `ret N` agrees with the Switch parameters (or, for `graph`, 3+ neighbours agree).

| method   | evidence |
|----------|----------|
| `manual` | `re0hd.overrides.txt` |
| `dti`    | MT Framework DTI objects (class name strings), their `getDTI`, `MyDTI::newInstance` and vtables |
| `vtable` | the slots of a matched vtable, in order (MSVC and Clang order overloads differently; that is undone) |
| `class`  | a PC-only MT class: its DTI name, and the slots it inherits from a matched parent |
| `string` | a string (or set of strings) only that function uses, on both sides |
| `call`   | inside matched functions, calls in the same order name each other |
| `table`  | arrays of function pointers (script commands, triggers), aligned by their matched entries |
| `order`  | a gap between two matched functions, filled in address order |
| `graph`  | the unmatched Switch function sharing the most matched callers and callees with it, in any order |
| `layout` | a gap between two matched methods of one class, filled from that class's unmatched methods that sort between them |
| `data`   | a global that matched functions use where their Switch versions use a named object |
| `import` | the import table, and the `jmp [__imp_X]` thunks |
| `fid`    | Ghidra's Function ID with the VS2012 x86 library (the C runtime) |

MSVC lays out a class's methods (within one source file) in the order of their decorated names, `?name@Class@@...`:
plain methods sort as `name@`, so `fireUpdate00` comes before `fireUpdate` (digits sort before `@`). Constructors,
destructors and operators don't follow it reliably and are left out. `layout` uses this to fill gaps, and `graph`
rejects a name that doesn't sort between same-class neighbours.

A hold-out run (`HOLDOUT=0.1`: hide a tenth of the vtable pairs and see what the other stages make of them) got the
strings 56 of 56 right, the call graph 90 of 92, `graph` 17 of 17, `layout` 40 of 41 and address order 6 of 8.
Against the class layout, 96% of `graph` names and 96% of `call` names sit between their same-class neighbours
(vtable names: 99.5%). `NO_GRAPH=1` turns the `graph` and `layout` stages off.

The C runtime is named by Function ID (about 400 functions). DirectX, XInput, DirectInput and Steam are named
where they are imported (`Direct3DCreate9`, `DirectInput8Create`, `XInputGetState`, the 16 `SteamAPI_*` and
`Steam*()` accessors); everything else in them is a COM or interface call through a vtable, which has no symbol
to name. XAudio2 isn't imported at all: the game creates it with `CoCreateInstance`. Its MT wrapper class is
`sSound::NativeSystemXAudio2`.

## Making the list again

You need your own copies of both games: the Switch `main` (decrypted with hactool, then decompressed to an
uncompressed NSO) and `re0hd.exe` with its SteamStub removed (Steamless). Function ID names come from a Ghidra
headless run that exports its functions with `ExportFunctionNames.java` (not in this repo); without
`GHIDRA_FUNCTIONS` there are no `fid` rows.

    pip install -r requirements.txt
    GHIDRA_FUNCTIONS=ghidra-functions.tsv python match.py main.nso re0hd.unpacked.exe <out dir> <repo root>
    cp <out dir>/re0hd.symbols.txt .

The first run analyses the exe for about four minutes and caches it next to `<out dir>`. With the repo root, the
report checks every `@address` tag of the loader's headers against the list. `suggest.py` ranks Switch candidates
for an unnamed function, to find overrides.
