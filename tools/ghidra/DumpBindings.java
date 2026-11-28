// Map Lua global names -> C functions by finding lua_setfield(L, LUA_GLOBALSINDEX, "name") call sites
// preceded by lua_pushcclosure(L, fn, 0); decompile each fn.
// Args: <outfile> <setfield_addr> <pushcclosure_addr>
// @category SK
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.address.*;
import ghidra.program.model.scalar.Scalar;
import java.io.*;
import java.util.*;

public class DumpBindings extends GhidraScript {
    String strAt(Address a) {
        Data d = getDataAt(a);
        if (d != null && d.hasStringValue()) return String.valueOf(d.getValue());
        try {
            StringBuilder sb = new StringBuilder();
            for (int i = 0; i < 64; i++) {
                byte b = getByte(a.add(i));
                if (b == 0) break;
                if (b < 0x20 || b > 0x7e) return null;
                sb.append((char) b);
            }
            return sb.length() > 0 ? sb.toString() : null;
        } catch (Exception e) { return null; }
    }

    List<Address> operandAddrs(Instruction ins) {
        List<Address> r = new ArrayList<>();
        for (int i = 0; i < ins.getNumOperands(); i++)
            for (Object o : ins.getOpObjects(i)) {
                if (o instanceof Scalar) {
                    long v = ((Scalar) o).getUnsignedValue();
                    try { r.add(toAddr(v)); } catch (Exception e) {}
                } else if (o instanceof Address) r.add((Address) o);
            }
        return r;
    }

    public void run() throws Exception {
        String[] a = getScriptArgs();
        PrintWriter out = new PrintWriter(new FileWriter(a[0]));
        Address setfield = toAddr(a[1]), pushcc = toAddr(a[2]);
        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        Listing l = currentProgram.getListing();
        Map<String, Function> map = new TreeMap<>();
        for (Reference ref : getReferencesTo(setfield)) {
            if (!ref.getReferenceType().isCall()) continue;
            Instruction ins = l.getInstructionAt(ref.getFromAddress());
            String name = null; Function fn = null;
            Instruction p = ins.getPrevious();
            for (int k = 0; k < 8 && p != null && name == null; k++, p = p.getPrevious())
                for (Address ad : operandAddrs(p)) { String s = strAt(ad); if (s != null) { name = s; break; } }
            // walk back to the pushcclosure call, then before it for a function pointer
            boolean seenPush = false;
            for (int k = 0; k < 20 && p != null && fn == null; k++, p = p.getPrevious()) {
                if (p.getFlowType().isCall()) {
                    Address[] fl = p.getFlows();
                    if (fl.length > 0 && fl[0].equals(pushcc)) { seenPush = true; continue; }
                    else if (seenPush) break;
                }
                if (!seenPush) continue;
                for (Address ad : operandAddrs(p)) {
                    Function f = getFunctionAt(ad);
                    if (f == null && getInstructionAt(ad) != null) f = createFunction(ad, null);
                    if (f != null) { fn = f; break; }
                }
            }
            if (name != null && fn != null && !map.containsKey(name)) map.put(name, fn);
            else if (name != null && fn == null) out.println("// UNRESOLVED " + name + " @ " + ref.getFromAddress());
        }
        out.println("// " + map.size() + " bindings");
        for (Map.Entry<String, Function> e : map.entrySet())
            out.println("// MAP " + e.getKey() + " = " + e.getValue().getName() + " @ " + e.getValue().getEntryPoint());
        for (Map.Entry<String, Function> e : map.entrySet()) {
            DecompileResults r = di.decompileFunction(e.getValue(), 120, monitor);
            out.println("\n// ######## API " + e.getKey() + " -> " + e.getValue().getName());
            out.println(r.decompileCompleted() ? r.getDecompiledFunction().getC() : "// decompile failed");
        }
        out.close();
    }
}
