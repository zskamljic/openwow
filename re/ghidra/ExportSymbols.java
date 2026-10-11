// Export the openwow symbol DB back out of the Ghidra project.
//
//   tools/ghidra.sh export
//
// Rebuilds re/symbols/*.tsv from what ImportSymbols.java wrote: the symbol name comes from
// Ghidra, and status/signature/reimpl/notes come from the machine-readable plate comment. That
// makes the round trip lossless - import then export leaves the TSV byte-identical - which is
// what lets anyone edit the TSV by hand and push it back into Ghidra.
//
// Set OW_EXPORT_ALL=1 to also list user symbols that have no plate comment (i.e. names applied
// in the Ghidra GUI), as extra rows with status `guess`.
//
// @category openwow
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Listing;
import ghidra.program.model.symbol.Symbol;
import ghidra.program.model.symbol.SymbolIterator;

import java.io.File;
import java.io.PrintWriter;
import java.util.Map;
import java.util.TreeMap;

public class ExportSymbols extends GhidraScript {

    private static final String MARKER = "openwow-symbol-db";

    @Override
    protected void run() throws Exception {
        String repo = System.getenv("OW_REPO");
        if (repo == null) repo = "/home/zan/git/cpp/openwow";
        String outDir = System.getenv("OW_EXPORT_DIR");
        if (outDir == null) outDir = repo + "/re/symbols";
        boolean all = "1".equals(System.getenv("OW_EXPORT_ALL"));

        // A row is identified by its address. Sorting by address keeps the TSV sorted as required.
        Map<Long, String[]> functions = new TreeMap<>();
        Map<Long, String[]> globals = new TreeMap<>();
        int orphanNames = 0;

        Listing listing = currentProgram.getListing();
        // getAllSymbols(true) iterates every symbol in the address space.
        SymbolIterator it = currentProgram.getSymbolTable().getAllSymbols(true);
        while (it.hasNext() && !monitor.isCancelled()) {
            Symbol s = it.next();
            if (s.getSource() != ghidra.program.model.symbol.SourceType.USER_DEFINED) continue;
            Address a = s.getAddress();
            String ghidraName = s.getName();
            ghidra.program.model.listing.CodeUnit cu = listing.getCodeUnitContaining(a);
            String comment = cu == null ? null : cu.getComment(ghidra.program.model.listing.CodeUnit.PLATE_COMMENT);
            if (comment == null || !comment.contains(MARKER)) {
                if (all) orphanNames++;
                continue;
            }
            Map<String, String> fields = parse(comment);
            // Ghidra rejects some characters, so the exported name is the symbol's, and we
            // keep whatever Ghidra has (which is what a user sees in the GUI).
            String status = fields.getOrDefault("status", "named");
            String notes = fields.getOrDefault("notes", "");
            // Prefer the name as written in the TSV: Ghidra sanitised it on the way in.
            String name = fields.getOrDefault("name", ghidraName);
            // Route by the table recorded at import time. Deciding with getFunctionAt() instead
            // would move every row whose address has no function (they become labels) into
            // globals.tsv, and the round trip would not be lossless.
            if ("functions".equals(fields.getOrDefault("table", ""))) {
                functions.put(a.getOffset(), new String[] {
                        addr(a), name, status, fields.getOrDefault("signature", ""),
                        fields.getOrDefault("reimpl", ""), notes });
            } else {
                globals.put(a.getOffset(), new String[] {
                        addr(a), name, status, fields.getOrDefault("type", ""), notes });
            }
        }

        File fdir = new File(outDir, "functions.tsv");
        File gdir = new File(outDir, "globals.tsv");
        writeTsv(fdir, "address\tname\tstatus\tsignature\treimpl\tnotes", functions);
        writeTsv(gdir, "address\tname\tstatus\ttype\tnotes", globals);
        String msg = "exported " + functions.size() + " function rows and " + globals.size()
                + " global rows to " + outDir;
        println(msg);
        String outPath = System.getenv("OW_QUERY_OUT");
        if (outPath != null) {
            try (java.io.PrintWriter w = new java.io.PrintWriter(new File(outPath), "UTF-8")) {
                w.println(msg);
            }
        }
        if (all && orphanNames > 0) {
            println(orphanNames + " user-defined symbols have no plate comment and were skipped");
        }
    }

    private void writeTsv(File file, String header, Map<Long, String[]> rows) throws Exception {
        try (PrintWriter w = new PrintWriter(file, "UTF-8")) {
            w.println(header);
            for (String[] r : rows.values()) w.println(String.join("\t", r));
        }
    }

    /** Parse the `key: value` lines that follow the marker. */
    static Map<String, String> parse(String comment) {
        Map<String, String> out = new TreeMap<>();
        boolean seen = false;
        for (String line : comment.split("\n")) {
            line = line.trim();
            if (!seen) {
                seen = line.equals(MARKER);
                continue;
            }
            int i = line.indexOf(':');
            if (i > 0) out.put(line.substring(0, i).trim(), line.substring(i + 1).trim());
        }
        return out;
    }

    static String addr(Address a) {
        return String.format("0x%08X", a.getOffset());
    }
}