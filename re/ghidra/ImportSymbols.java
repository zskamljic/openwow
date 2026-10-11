// Import re/symbols/*.tsv into the persistent Ghidra project.
//
//   tools/ghidra.sh import
//
// Writes, for every row:
//   * the function (or a plain label, if Ghidra has no function there) named after the TSV `name`;
//   * a machine-readable plate comment holding the remaining columns, so ExportSymbols.java can
//     rebuild the exact same row. That is what makes the round trip lossless.
//
// Plate comment layout (one `key: value` per line, after a marker line):
//
//     openwow-symbol-db
//     status: named
//     signature: void __cdecl(void* L)
//     reimpl: ow::net::ByteReader::readI32
//     notes: Lua registration entry "GetFieldSize"; table 0x00ac1118
//
// re/types/*.h is also parsed and applied as data types, when OW_TYPES_DIR is set.
//
// NOTE: this opens the project read-write, so it takes the project lock exclusively - queries
// from other agents fail while an import runs. Keep it short.
// @category openwow
import ghidra.app.script.GhidraScript;
import ghidra.app.util.cparser.C.CParser;
import ghidra.app.util.cparser.CPP.PreProcessor;
import ghidra.program.model.address.Address;
import ghidra.program.model.data.DataTypeManager;
import ghidra.program.model.listing.Function;
import ghidra.program.model.symbol.SourceType;
import ghidra.program.model.symbol.Symbol;

import java.io.BufferedReader;
import java.io.File;
import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.FileReader;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;
import java.util.List;

public class ImportSymbols extends GhidraScript {

    /** Marker line that identifies a plate comment written by this script. */
    public static final String MARKER = "openwow-symbol-db";

    @Override
    protected void run() throws Exception {
        String repo = System.getenv("OW_REPO");
        if (repo == null) repo = "/home/zan/git/cpp/openwow";
        List<File> files = new ArrayList<>();
        files.add(new File(repo, "re/symbols/functions.tsv"));
        files.add(new File(repo, "re/symbols/globals.tsv"));

        int applied = 0, missing = 0, renamed = 0, labelled = 0, skipped = 0;
        for (File f : files) {
            if (!f.exists()) {
                println("missing " + f);
                continue;
            }
            int[] counts = importTsv(f, f.getName().startsWith("functions") ? "functions" : "globals");
            if (f.getName().startsWith("functions")) {
                renamed += counts[0]; labelled += counts[1]; skipped += counts[2];
            } else {
                applied += counts[0]; missing += counts[1];
            }
            println(f.getName() + ": " + counts[0] + " renamed, " + counts[1]
                    + " labelled/missing, " + counts[2] + " skipped");
        }
        println("total: " + renamed + " functions renamed, " + labelled + " labels created, "
                + applied + " globals applied, " + missing + " globals not present, "
                + skipped + " skipped");

        applyTypes(repo);
    }

    /** Returns {renamed, labelledOrMissing, skipped}. */
    private int[] importTsv(File file, String table) throws Exception {
        int renamed = 0, labelled = 0, skipped = 0;
        try (BufferedReader r = new BufferedReader(new FileReader(file))) {
            String header = r.readLine();
            if (header == null) return new int[] { 0, 0, 0 };
            String[] cols = header.split("\t", -1);
            int iAddr = indexOf(cols, "address");
            int iName = indexOf(cols, "name");
            int iStatus = indexOf(cols, "status");
            int iReimpl = indexOf(cols, "reimpl");
            int iNotes = indexOf(cols, "notes");
            int iSignature = indexOf(cols, "signature");
            int iType = indexOf(cols, "type");
            if (iAddr < 0 || iName < 0) throw new Exception("no address/name column in " + file);

            String line;
            while ((line = r.readLine()) != null) {
                if (line.trim().isEmpty()) continue;
                String[] f = line.split("\t", -1);
                if (f.length <= Math.max(iAddr, iName)) { skipped++; continue; }
                String addrText = f[iAddr].trim();
                if (addrText.isEmpty()) { skipped++; continue; }
                Address a = toAddr(parseHex(addrText));
                if (a == null) { skipped++; continue; }

                String name = f[iName].trim();
                if (name.isEmpty()) { skipped++; continue; }
                String safe = sanitize(name);
                if (safe == null) { skipped++; continue; }

                StringBuilder note = new StringBuilder();
                note.append(MARKER).append('\n');
                // Record which TSV this row came from. Export must use this, not "is there a
                // function at this address": a row whose address Ghidra has no function for
                // becomes a label, and would otherwise be written to globals.tsv instead.
                append(note, "table", table);
                // The name as written in the TSV. Ghidra identifiers cannot contain '?', '$',
                // '@' etc., so it is sanitised on the way in; keeping the original here is what
                // makes the round trip exact for the RTTI template names.
                append(note, "name", name);
                append(note, "status", get(f, iStatus));
                append(note, iSignature >= 0 ? "signature" : "type",
                        iSignature >= 0 ? get(f, iSignature) : get(f, iType));
                append(note, "reimpl", get(f, iReimpl));
                append(note, "notes", get(f, iNotes));

                Function fn = getFunctionAt(a);
                if (fn != null) {
                    try {
                        fn.setName(safe, SourceType.USER_DEFINED);
                        setPlateComment(a, note.toString());
                        renamed++;
                    } catch (Exception e) {
                        println("cannot rename " + a + " to " + safe + ": " + e);
                        skipped++;
                    }
                } else {
                    // Not a known function: put a label there instead, so the address is still
                    // findable by name. This is normal for globals and type descriptors.
                    try {
                        Symbol existing = currentProgram.getSymbolTable().getPrimarySymbol(a);
                        if (existing == null || !safe.equals(existing.getName())) {
                            createLabel(a, safe, false);
                        }
                        setPlateComment(a, note.toString());
                        labelled++;
                    } catch (Exception e) {
                        println("cannot label " + a + " as " + safe + ": " + e);
                    }
                }
            }
        }
        return new int[] { renamed, labelled, skipped };
    }

    /**
     * Parse re/types/*.h with Ghidra's own C parser and add the data types to the program.
     *
     * The two stages are driven by hand rather than through CParserUtils.parseHeaderFiles:
     * that helper throws on a bad header and loses the parser messages, and one bad header would
     * abort the whole import. Doing it here means every header is attempted and every diagnostic
     * reaches the log.
     *
     * The preprocessor must run first - CParser alone chokes on `#include`. Include paths are read
     * from OW_INCLUDE_DIR (colon-separated) or `re/types/include` when that directory exists, so
     * the headers do not need the host's /usr/include.
     */
    private void applyTypes(String repo) {
        String dir = System.getenv("OW_TYPES_DIR");
        if (dir == null) dir = repo + "/re/types";
        File[] headers = new File(dir).listFiles((f) -> f.getName().endsWith(".h")
                && f.getParentFile() != null && !f.getParentFile().getName().equals("include"));
        if (headers == null || headers.length == 0) {
            println("no type headers in " + dir);
            return;
        }
        // Sort so the import order is reproducible (a header may depend on an earlier one).
        Arrays.sort(headers, Comparator.comparing(File::getName));

        DataTypeManager dtm = currentProgram.getDataTypeManager();
        int before = dtm.getDataTypeCount(true);

        // ---- stage 1: preprocessor (expands #include and macros) ----
        ByteArrayOutputStream expanded = new ByteArrayOutputStream();
        PreProcessor cpp;
        try {
            cpp = new PreProcessor(new String[0]);
        } catch (Exception e) {
            println("types: cannot create preprocessor: " + e);
            return;
        }
        String incDir = System.getenv("OW_INCLUDE_DIR");
        if (incDir == null && new File(dir, "include").isDirectory()) incDir = dir + "/include";
        if (incDir != null) {
            for (String p : incDir.split(File.pathSeparator)) {
                if (!p.isBlank()) cpp.addIncludePath(p);
                println("types: include path " + p);
            }
        }
        cpp.setOutputStream(expanded);
        for (File h : headers) {
            try {
                cpp.parse(h.getAbsolutePath());
            } catch (Exception e) {
                println("types: preprocessor failed on " + h.getName() + ": " + e);
            }
        }
        reportMessages("cpp", cpp.getParseMessages());

        // ---- stage 2: C parser, into the program's data type manager ----
        // storeDataType must be true (the 1-arg constructor sets it false), otherwise the
        // types are parsed into memory and then thrown away.
        CParser cParser = new CParser(dtm, true, new DataTypeManager[0]);
        cParser.setMonitor(monitor);
        try {
            cParser.parse(new ByteArrayInputStream(expanded.toByteArray()));
        } catch (Exception e) {
            println("types: C parse failed: " + e);
        }
        reportMessages("c", cParser.getParseMessages());

        println("types: " + (dtm.getDataTypeCount(true) - before) + " data type(s) added from "
                + headers.length + " header(s) in " + dir);
    }

    /** Print a parser's multi-line message block, indented, skipping blank lines. */
    private void reportMessages(String tag, String messages) {
        if (messages == null || messages.isBlank()) return;
        for (String line : messages.split("\\R")) {
            if (!line.isBlank()) println("types: " + tag + ": " + line);
        }
    }

    // ---------------------------------------------------------------- helpers
    static void append(StringBuilder sb, String key, String value) {
        if (value == null || value.isEmpty()) return;
        // Values are single-line; fold newlines so the marker stays parseable.
        sb.append(key).append(": ").append(value.replace("\r", " ").replace("\n", " ")).append('\n');
    }

    static String get(String[] f, int i) {
        return (i >= 0 && i < f.length) ? f[i].trim() : "";
    }

    static int indexOf(String[] cols, String name) {
        for (int i = 0; i < cols.length; i++) {
            if (cols[i].trim().equals(name)) return i;
        }
        return -1;
    }

    static long parseHex(String s) {
        String t = s.trim();
        if (t.startsWith("0x") || t.startsWith("0X")) t = t.substring(2);
        return Long.parseUnsignedLong(t, 16);
    }

    /**
     * Ghidra identifiers: letters, digits, underscore, and `::` for namespaces. Anything else is
     * replaced with `_`. Returns null when nothing usable is left.
     */
    static String sanitize(String name) {
        StringBuilder sb = new StringBuilder();
        boolean lastSep = false;
        for (int i = 0; i < name.length(); i++) {
            char c = name.charAt(i);
            if (c == ':' && i + 1 < name.length() && name.charAt(i + 1) == ':') {
                if (sb.length() > 0 && !lastSep) sb.append("::");
                lastSep = true;
                i++;
                continue;
            }
            lastSep = false;
            if (Character.isLetterOrDigit(c) || c == '_') sb.append(c);
            else sb.append('_');
        }
        String s = sb.toString().replaceAll("(^_+|_+$)", "");
        if (s.isEmpty()) return null;
        if (Character.isDigit(s.charAt(0))) return "a_" + s;
        return s;
    }
}