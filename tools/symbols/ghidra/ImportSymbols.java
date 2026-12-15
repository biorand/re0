// Names re0hd.exe (Jan 28 2025 build, Steamless-unpacked) from re0hd.ghidra.txt, which export.py writes from
// re0hd.symbols.txt. Functions get their namespaces (game::door::sDoorLoad) and the full Switch signature as a plate
// comment; data gets a label. Run it from the Script Manager, or headless with -postScript ImportSymbols.java <file>.
// @category BioRand

import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.symbol.Namespace;
import ghidra.program.model.symbol.SourceType;
import ghidra.program.model.symbol.SymbolTable;
import ghidra.app.cmd.function.CreateFunctionCmd;

import java.io.BufferedReader;
import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;

public class ImportSymbols extends GhidraScript {
    @Override
    protected void run() throws Exception {
        File file = getScriptArgs().length > 0 ? new File(getScriptArgs()[0]) : askFile("re0hd.ghidra.txt", "Import");
        SymbolTable st = currentProgram.getSymbolTable();
        int functions = 0, labels = 0, failed = 0;
        try (BufferedReader r = Files.newBufferedReader(file.toPath(), StandardCharsets.UTF_8)) {
            String line;
            while ((line = r.readLine()) != null) {
                String[] p = line.split("\t", 4);
                if (p.length < 4) {
                    continue;
                }
                Address a = toAddr(Long.parseLong(p[0], 16));
                String full = p[3];
                List<String> parts = split(stripParams(full));
                String name = sanitize(parts.remove(parts.size() - 1));
                try {
                    // One level at a time: a template argument (cGameSystem<game::save::sSaveManager>) holds ::.
                    Namespace ns = currentProgram.getGlobalNamespace();
                    for (String part : sanitizeAll(parts)) {
                        Namespace child = st.getNamespace(part, ns);
                        ns = child != null ? child : st.createNameSpace(ns, part, SourceType.IMPORTED);
                    }
                    if (p[1].equals("f")) {
                        Function f = getFunctionAt(a);
                        if (f == null) {
                            new CreateFunctionCmd(a).applyTo(currentProgram);
                            f = getFunctionAt(a);
                        }
                        if (f == null) {
                            failed++;
                            continue;
                        }
                        f.setParentNamespace(ns);
                        f.setName(name, SourceType.IMPORTED);
                        setPlateComment(a, full + "\n(" + p[2] + ")");
                        functions++;
                    } else {
                        st.createLabel(a, name, ns, SourceType.IMPORTED).setPrimary();
                        labels++;
                    }
                } catch (Exception e) {
                    failed++;
                    printerr(p[0] + " " + full + ": " + e.getMessage());
                }
            }
        }
        println("ImportSymbols: " + functions + " functions, " + labels + " labels, " + failed + " failed");
    }

    // game::a::B<x::y>::f(int) const -> game::a::B<x::y>::f
    static String stripParams(String s) {
        int depth = 0;
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (c == '<') depth++;
            else if (c == '>') depth--;
            else if (c == '(' && depth == 0 && i > 0 && s.charAt(0) != '`') return s.substring(0, i);
        }
        return s;
    }

    // Splits on :: outside template arguments and quotes.
    static List<String> split(String s) {
        List<String> out = new ArrayList<>();
        int depth = 0, start = 0;
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (c == '<' || c == '`' && depth == 0) depth++;
            else if (c == '>' || c == '\'' && depth > 0) depth--;
            else if (depth == 0 && c == ':' && i + 1 < s.length() && s.charAt(i + 1) == ':') {
                out.add(s.substring(start, i));
                start = i + 2;
                i++;
            }
        }
        out.add(s.substring(start));
        return out;
    }

    static String sanitize(String s) {
        return s.replace(' ', '_');
    }

    static List<String> sanitizeAll(List<String> parts) {
        List<String> out = new ArrayList<>();
        for (String s : parts) out.add(sanitize(s));
        return out;
    }
}
