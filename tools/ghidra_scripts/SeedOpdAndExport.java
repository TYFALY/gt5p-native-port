// Seeds functions from the PS3 .opd table, sets r2 (TOC), runs analysis, exports function map.
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.lang.Register;
import ghidra.app.cmd.disassemble.DisassembleCommand;
import ghidra.app.cmd.function.CreateFunctionCmd;
import java.io.*;
import java.math.BigInteger;
import java.util.*;

public class SeedOpdAndExport extends GhidraScript {
  public void run() throws Exception {
    String[] args = getScriptArgs();
    String mode = args.length > 0 ? args[0] : "seed";
    Memory mem = currentProgram.getMemory();
    AddressSpace sp = currentProgram.getAddressFactory().getDefaultAddressSpace();
    if (mode.equals("seed")) {
      long opd = 0xf8d158L, end = opd + 0x922c0L;
      Register r2 = currentProgram.getRegister("r2");
      int n = 0;
      for (long a = opd; a < end; a += 8) {
        long f = mem.getInt(sp.getAddress(a)) & 0xffffffffL;
        long toc = mem.getInt(sp.getAddress(a + 4)) & 0xffffffffL;
        if (f < 0x10000L || f >= 0xf40000L) continue;
        Address fa = sp.getAddress(f);
        try { currentProgram.getProgramContext().setValue(r2, fa, fa, BigInteger.valueOf(toc)); } catch (Exception e) {}
        new DisassembleCommand(fa, null, true).applyTo(currentProgram, monitor);
        if (getFunctionAt(fa) == null) new CreateFunctionCmd(fa).applyTo(currentProgram, monitor);
        n++;
        if ((n & 4095) == 0) println("seeded " + n);
      }
      println("seeded total " + n);
    } else {
      PrintWriter pw = new PrintWriter(new FileWriter(args[1]));
      pw.println("entry,size,name,callers,callees");
      for (Function f : currentProgram.getFunctionManager().getFunctions(true)) {
        pw.printf("0x%08x,%d,%s,%d,%d%n", f.getEntryPoint().getOffset(), f.getBody().getNumAddresses(),
          f.getName(), f.getCallingFunctions(monitor).size(), f.getCalledFunctions(monitor).size());
      }
      pw.close();
      println("exported " + currentProgram.getFunctionManager().getFunctionCount() + " functions");
    }
  }
}
