// Rename functions from a "addr name" file. Args: <mapfile>
// @category SK
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.SourceType;
import java.nio.file.*;

public class Rename extends GhidraScript {
    public void run() throws Exception {
        int n = 0;
        for (String line : Files.readAllLines(Paths.get(getScriptArgs()[0]))) {
            line = line.trim();
            if (line.isEmpty() || line.startsWith("#")) continue;
            String[] p = line.split("\\s+");
            Function f = getFunctionAt(toAddr(p[0]));
            if (f == null) f = createFunction(toAddr(p[0]), p[1]);
            if (f != null) { f.setName(p[1], SourceType.USER_DEFINED); n++; }
            else println("no func at " + p[0]);
        }
        println("renamed " + n);
    }
}
