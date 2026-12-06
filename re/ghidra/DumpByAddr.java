import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.listing.*;
import java.io.*;
public class DumpByAddr extends GhidraScript {
    public void run() throws Exception {
        String[] a = getScriptArgs();
        PrintWriter w = new PrintWriter(new FileWriter(a[0]));
        DecompInterface dec = new DecompInterface(); dec.openProgram(currentProgram);
        for (int i = 1; i < a.length; i++) {
            Function f = getFunctionContaining(toAddr(a[i]));
            if (f == null) { w.println("// no function at " + a[i]); continue; }
            w.println("\n//==================== " + f.getName() + " @ " + f.getEntryPoint());
            DecompileResults r = dec.decompileFunction(f, 120, monitor);
            w.println(r != null && r.decompileCompleted() ? r.getDecompiledFunction().getC() : "// failed");
        }
        w.close();
    }
}
