// Decompile functions referencing given strings (and their callees to depth N).
// Args: <outfile> <depth> <substring | @addr (func) | ^addr (its callers)>...
// @category SK
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.data.StringDataInstance;
import ghidra.program.model.symbol.*;
import ghidra.program.model.address.*;
import java.io.*;
import java.util.*;

public class DumpRefs extends GhidraScript {
    DecompInterface di;
    PrintWriter out;
    Set<Function> done = new HashSet<>();

    void dump(Function f, int depth, String why) throws Exception {
        if (f == null || f.isThunk() || done.contains(f)) return;
        done.add(f);
        DecompileResults r = di.decompileFunction(f, 120, monitor);
        out.println("// ===== " + f.getName() + " @ " + f.getEntryPoint() + "  [" + why + "]");
        out.println(r.decompileCompleted() ? r.getDecompiledFunction().getC() : "// decompile failed: " + r.getErrorMessage());
        if (depth > 0)
            for (Function c : f.getCalledFunctions(monitor)) dump(c, depth - 1, "callee of " + f.getName());
    }

    public void run() throws Exception {
        String[] a = getScriptArgs();
        out = new PrintWriter(new FileWriter(a[0]));
        int depth = Integer.parseInt(a[1]);
        di = new DecompInterface();
        di.openProgram(currentProgram);
        Listing l = currentProgram.getListing();
        for (int i = 2; i < a.length; i++)
            if (a[i].startsWith("@")) dump(getFunctionAt(toAddr(a[i].substring(1))), depth, "requested");
            else if (a[i].startsWith("^")) {
                Function t = getFunctionAt(toAddr(a[i].substring(1)));
                for (Function c : t.getCallingFunctions(monitor)) dump(c, depth, "caller of " + t.getName());
            }
        for (Data d : l.getDefinedData(true)) {
            if (!d.hasStringValue()) continue;
            String s = String.valueOf(d.getValue());
            for (int i = 2; i < a.length; i++) {
                if (a[i].startsWith("@") || a[i].startsWith("^") || !s.contains(a[i])) continue;
                out.println("// STRING \"" + s.replace("\n", "\\n") + "\" @ " + d.getAddress());
                for (Reference ref : getReferencesTo(d.getAddress())) {
                    Function f = getFunctionContaining(ref.getFromAddress());
                    out.println("//   ref from " + ref.getFromAddress() + " in " + (f == null ? "?" : f.getName()));
                    dump(f, depth, "refs \"" + a[i] + "\"");
                }
            }
        }
        out.close();
    }
}
