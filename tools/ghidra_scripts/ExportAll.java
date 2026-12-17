// Exports greppable text from the GT5P program.
// args: <outdir> [decomp]
//   calls.txt    caller_entry callsite callee_entry           (one line per call reference)
//   strrefs.txt  func_entry  ref_addr  string_addr  "text"      (every reference to a defined string)
//   datarefs.txt func_entry  ref_addr  target_addr               (non-call references into data)
//   decomp/decomp_<NN>.c  (with "decomp") every function, split in files by entry>>16, header "// == FUN @ addr"
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.address.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.data.StringDataInstance;
import java.io.*;
import java.util.*;

public class ExportAll extends GhidraScript {
    public void run() throws Exception {
        String[] args = getScriptArgs();
        File dir = new File(args[0]); dir.mkdirs();
        boolean decomp = args.length > 1 && args[1].equals("decomp");
        Listing lst = currentProgram.getListing();
        ReferenceManager rm = currentProgram.getReferenceManager();
        FunctionManager fm = currentProgram.getFunctionManager();

        PrintWriter calls = new PrintWriter(new FileWriter(new File(dir, "calls.txt")));
        PrintWriter drefs = new PrintWriter(new FileWriter(new File(dir, "datarefs.txt")));
        int nc = 0, nd = 0;
        for (Function f : fm.getFunctions(true)) {
            for (Address a : f.getBody().getAddresses(true)) {
                for (Reference r : rm.getReferencesFrom(a)) {
                    Address to = r.getToAddress();
                    if (r.getReferenceType().isCall()) {
                        Function g = fm.getFunctionAt(to);
                        calls.printf("%08x %08x %08x%n", f.getEntryPoint().getOffset(), a.getOffset(), g != null ? g.getEntryPoint().getOffset() : to.getOffset());
                        nc++;
                    } else if (r.getReferenceType().isData()) {
                        drefs.printf("%08x %08x %08x%n", f.getEntryPoint().getOffset(), a.getOffset(), to.getOffset());
                        nd++;
                    }
                }
            }
        }
        calls.close(); drefs.close();
        println("calls " + nc + " datarefs " + nd);

        PrintWriter srefs = new PrintWriter(new FileWriter(new File(dir, "strrefs.txt")));
        int ns = 0;
        for (Data d : lst.getDefinedData(true)) {
            if (!d.hasStringValue()) continue;
            String s = StringDataInstance.getStringDataInstance(d).getStringValue();
            if (s == null) continue;
            s = s.replace("\n", "\\n").replace("\r", "\\r");
            for (Reference r : rm.getReferencesTo(d.getAddress())) {
                Function f = fm.getFunctionContaining(r.getFromAddress());
                srefs.printf("%08x %08x %08x \"%s\"%n", f != null ? f.getEntryPoint().getOffset() : 0L, r.getFromAddress().getOffset(), d.getAddress().getOffset(), s);
                ns++;
            }
        }
        srefs.close();
        println("string refs " + ns);

        if (!decomp) return;
        File dd = new File(dir, "decomp"); dd.mkdirs();
        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        Map<Long, PrintWriter> outs = new HashMap<>();
        int n = 0;
        for (Function f : fm.getFunctions(true)) {
            if (monitor.isCancelled()) break;
            long e = f.getEntryPoint().getOffset(), key = e >> 16;
            PrintWriter pw = outs.get(key);
            if (pw == null) { pw = new PrintWriter(new FileWriter(new File(dd, String.format("decomp_%04x.c", key)))); outs.put(key, pw); }
            DecompileResults r = di.decompileFunction(f, 30, monitor);
            pw.printf("// == %s @ %08x%n", f.getName(), e);
            pw.println(r.getDecompiledFunction() != null ? r.getDecompiledFunction().getC() : "// failed: " + r.getErrorMessage());
            if ((++n & 1023) == 0) { println("decompiled " + n); for (PrintWriter p : outs.values()) p.flush(); }
        }
        for (PrintWriter p : outs.values()) p.close();
        println("decompiled total " + n);
    }
}
