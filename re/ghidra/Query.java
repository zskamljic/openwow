// Read-only query tool over the persistent openwow Ghidra project.
// Run through tools/ghidra.sh, e.g.:
//   tools/ghidra.sh q "strings NetClient" "xrefs 0xa26cf4" "decompile 0x0063ab20"
// Commands (addresses in hex, with or without 0x):
//   strings <substring>      defined strings containing substring (case-insensitive)
//   xrefs <addr>             references to addr, with the containing function
//   func <addr>              function containing addr: entry, name, signature, size, callers, callees
//   decompile <addr>         decompiled C of the function containing addr
//   disasm <addr> [count]    instructions starting at addr (default 40)
//   callers <addr>           functions calling the function containing addr
//   symbol <name>            addresses of symbols with exactly this name
//   rtti <substring>         RTTI type-descriptor names (".?AV...") containing substring
//   dwords <addr> [count]    32-bit values at addr (default 8), with symbol/string at each value
//   grepfn <start> <end> <text>  decompile every function in [start, end) and print those whose C contains text
//   imm <hex> [limit]        instructions with this scalar operand (e.g. a FourCC like 4d435348), default limit 50
// @category openwow
import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Data;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.Instruction;
import ghidra.program.model.symbol.Reference;
import ghidra.program.model.symbol.Symbol;
import ghidra.program.util.DefinedStringIterator;

import java.io.FileOutputStream;
import java.io.PrintStream;

public class Query extends GhidraScript {
    private PrintStream out;
    private DecompInterface decomp;

    @Override
    protected void run() throws Exception {
        String outPath = System.getenv("OW_QUERY_OUT");
        out = outPath != null ? new PrintStream(new FileOutputStream(outPath, true), true) : System.out;
        for (String command : getScriptArgs()) {
            out.println("### " + command);
            try {
                execute(command.trim().split("\\s+"));
            } catch (Exception e) {
                out.println("error: " + e);
            }
            out.println();
        }
        if (decomp != null) decomp.dispose();
    }

    private Address addr(String s) {
        return toAddr(Long.parseUnsignedLong(s.startsWith("0x") ? s.substring(2) : s, 16));
    }

    private String describe(Address a) {
        Function f = getFunctionContaining(a);
        return f == null ? a.toString() : a + " in " + f.getName() + " @ " + f.getEntryPoint();
    }

    private void execute(String[] c) throws Exception {
        switch (c[0]) {
            case "strings": {
                String needle = String.join(" ", java.util.Arrays.copyOfRange(c, 1, c.length)).toLowerCase();
                for (Data d : DefinedStringIterator.forProgram(currentProgram)) {
                    Object v = d.getValue();
                    if (v != null && v.toString().toLowerCase().contains(needle))
                        out.println(d.getAddress() + "  " + v);
                }
                break;
            }
            case "xrefs":
                for (Reference r : getReferencesTo(addr(c[1])))
                    out.println(r.getReferenceType() + "  " + describe(r.getFromAddress()));
                break;
            case "func": {
                Function f = getFunctionContaining(addr(c[1]));
                if (f == null) { out.println("no function"); break; }
                out.println("entry     " + f.getEntryPoint());
                out.println("name      " + f.getName(true));
                out.println("signature " + f.getSignature().getPrototypeString());
                out.println("size      " + f.getBody().getNumAddresses());
                for (Function g : f.getCallingFunctions(monitor)) out.println("caller    " + g.getEntryPoint() + " " + g.getName(true));
                for (Function g : f.getCalledFunctions(monitor)) out.println("callee    " + g.getEntryPoint() + " " + g.getName(true));
                break;
            }
            case "callers": {
                Function f = getFunctionContaining(addr(c[1]));
                if (f == null) { out.println("no function"); break; }
                for (Function g : f.getCallingFunctions(monitor)) out.println(g.getEntryPoint() + " " + g.getName(true));
                break;
            }
            case "decompile": {
                Function f = getFunctionContaining(addr(c[1]));
                if (f == null) { out.println("no function"); break; }
                if (decomp == null) {
                    decomp = new DecompInterface();
                    decomp.openProgram(currentProgram);
                }
                DecompileResults r = decomp.decompileFunction(f, 120, monitor);
                out.println(r.decompileCompleted() ? r.getDecompiledFunction().getC() : "decompile failed: " + r.getErrorMessage());
                break;
            }
            case "disasm": {
                int n = c.length > 2 ? Integer.parseInt(c[2]) : 40;
                Instruction ins = getInstructionAt(addr(c[1]));
                if (ins == null) ins = getInstructionAfter(addr(c[1]));
                for (int i = 0; i < n && ins != null; i++, ins = ins.getNext())
                    out.println(ins.getAddress() + "  " + ins);
                break;
            }
            case "symbol":
                for (Symbol s : currentProgram.getSymbolTable().getSymbols(c[1]))
                    out.println(s.getAddress() + "  " + s.getName(true) + "  " + s.getSymbolType());
                break;
            case "rtti": {
                String needle = c.length > 1 ? c[1].toLowerCase() : "";
                for (Data d : DefinedStringIterator.forProgram(currentProgram)) {
                    Object v = d.getValue();
                    if (v == null) continue;
                    String s = v.toString();
                    if (s.startsWith(".?A") && s.toLowerCase().contains(needle)) out.println(d.getAddress() + "  " + s);
                }
                break;
            }
            case "dwords": {
                int n = c.length > 2 ? Integer.parseInt(c[2]) : 8;
                Address a = addr(c[1]);
                for (int i = 0; i < n; i++, a = a.add(4)) {
                    long v = getInt(a) & 0xffffffffL;
                    String note = "";
                    try {
                        Address t = toAddr(v);
                        Data d = getDataAt(t);
                        Function f = getFunctionAt(t);
                        if (f != null) note = "fn " + f.getName(true);
                        else if (d != null && d.hasStringValue()) note = "\"" + d.getValue() + "\"";
                    } catch (Exception ignored) {
                    }
                    out.println(a + "  " + String.format("%08x", v) + "  " + note);
                }
                break;
            }
            case "grepfn": {
                Address start = addr(c[1]), end = addr(c[2]);
                String needle = String.join(" ", java.util.Arrays.copyOfRange(c, 3, c.length));
                if (decomp == null) {
                    decomp = new DecompInterface();
                    decomp.openProgram(currentProgram);
                }
                for (Function f : currentProgram.getFunctionManager().getFunctions(start, true)) {
                    if (f.getEntryPoint().compareTo(end) >= 0 || monitor.isCancelled()) break;
                    DecompileResults r = decomp.decompileFunction(f, 60, monitor);
                    if (!r.decompileCompleted()) continue;
                    String code = r.getDecompiledFunction().getC();
                    if (code.contains(needle)) {
                        out.println("== " + f.getEntryPoint() + " " + f.getName());
                        for (String line : code.split("\n")) if (line.contains(needle)) out.println("   " + line.trim());
                    }
                }
                break;
            }
            case "imm": {
                long want = Long.parseUnsignedLong(c[1].startsWith("0x") ? c[1].substring(2) : c[1], 16);
                int limit = c.length > 2 ? Integer.parseInt(c[2]) : 50, found = 0;
                for (Instruction ins : currentProgram.getListing().getInstructions(true)) {
                    if (found >= limit || monitor.isCancelled()) break;
                    for (int op = 0; op < ins.getNumOperands(); op++) {
                        for (Object o : ins.getOpObjects(op)) {
                            if (o instanceof ghidra.program.model.scalar.Scalar sc && (sc.getUnsignedValue() & 0xffffffffL) == want) {
                                out.println(describe(ins.getAddress()) + "  " + ins);
                                found++;
                            }
                        }
                    }
                }
                break;
            }
            default:
                out.println("unknown command " + c[0]);
        }
    }
}
