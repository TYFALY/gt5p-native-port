// args: <out> <name substring>
import ghidra.app.script.GhidraScript;
import ghidra.program.model.symbol.*;
import ghidra.program.model.listing.*;
import java.io.*;
public class XrefsTo extends GhidraScript {
    public void run() throws Exception {
        String[] a = getScriptArgs(); PrintWriter o = new PrintWriter(new FileWriter(a[0]));
        SymbolIterator it = currentProgram.getSymbolTable().getAllSymbols(true);
        while (it.hasNext()) { Symbol s = it.next(); if (!s.getName().contains(a[1])) continue;
            o.println("SYM " + s.getName() + " @ " + s.getAddress());
            for (Reference r : getReferencesTo(s.getAddress())) { Function f = getFunctionContaining(r.getFromAddress());
                o.println("  ref from " + r.getFromAddress() + " in " + (f == null ? "?" : f.getEntryPoint().toString())); } }
        o.close(); } }
