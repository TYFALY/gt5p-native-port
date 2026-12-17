// Exports computed-jump (bctr) sites and their resolved targets: "site target target ..."
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import java.io.*;

public class ExportJumpTables extends GhidraScript {
  public void run() throws Exception {
    PrintWriter pw = new PrintWriter(new FileWriter(getScriptArgs()[0]));
    int sites = 0, targets = 0;
    InstructionIterator it = currentProgram.getListing().getInstructions(true);
    while (it.hasNext()) {
      Instruction ins = it.next();
      if (!ins.getFlowType().isComputed() || ins.getFlowType().isCall()) continue;
      StringBuilder sb = new StringBuilder(String.format("%08x", ins.getAddress().getOffset()));
      int n = 0;
      for (Reference r : ins.getReferencesFrom()) {
        if (r.getReferenceType().isFlow()) { sb.append(String.format(" %08x", r.getToAddress().getOffset())); n++; }
      }
      if (n > 0) { pw.println(sb); sites++; targets += n; }
    }
    pw.close();
    println("jump table sites " + sites + " targets " + targets);
  }
}
