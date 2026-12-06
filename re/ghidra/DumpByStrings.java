import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.address.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.data.*;
import java.io.*;
import java.util.*;

public class DumpByStrings extends GhidraScript {
    public void run() throws Exception {
        String[] args = getScriptArgs();
        String outPath = args[0];
        List<String> needles = new ArrayList<>();
        for (int i = 1; i < args.length; i++) needles.add(args[i]);
        DecompInterface dec = new DecompInterface();
        dec.openProgram(currentProgram);
        Map<Function, Set<String>> hits = new LinkedHashMap<>();
        DataIterator it = currentProgram.getListing().getDefinedData(true);
        while (it.hasNext()) {
            Data d = it.next();
            if (!(d.getValue() instanceof String)) continue;
            String s = (String) d.getValue();
            for (String n : needles) {
                if (!s.contains(n)) continue;
                for (Reference r : getReferencesTo(d.getAddress())) {
                    Function f = getFunctionContaining(r.getFromAddress());
                    if (f != null) hits.computeIfAbsent(f, k -> new LinkedHashSet<>()).add(n);
                }
            }
        }
        PrintWriter w = new PrintWriter(new FileWriter(outPath));
        w.println("// program: " + currentProgram.getName() + "  functions: " + hits.size());
        for (Map.Entry<Function, Set<String>> e : hits.entrySet()) {
            Function f = e.getKey();
            w.println("\n//==================== " + f.getName() + " @ " + f.getEntryPoint() + "  size=" + f.getBody().getNumAddresses() + "  strings=" + e.getValue());
            Set<Function> callers = f.getCallingFunctions(monitor);
            StringBuilder cs = new StringBuilder();
            for (Function c : callers) cs.append(c.getName()).append("@").append(c.getEntryPoint()).append(" ");
            w.println("// callers: " + cs);
            DecompileResults res = dec.decompileFunction(f, 120, monitor);
            if (res != null && res.decompileCompleted()) w.println(res.getDecompiledFunction().getC());
            else w.println("// decompile failed");
        }
        w.close();
        println("wrote " + outPath + " with " + hits.size() + " functions");
    }
}
