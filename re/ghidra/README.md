Ghidra scripts for syncing `re/symbols/*.tsv` and `re/types/*.h` with the local Ghidra project
at `/home/zan/git/cpp/openwow-ghidra`. Drive them through `tools/ghidra.sh`, not directly:

```sh
tools/ghidra.sh import        # TSV names + comments, then re/types/*.h data types
tools/ghidra.sh export [dir]  # write the DB back out of the project (default re/symbols)
tools/ghidra.sh check         # export to a scratch dir and diff - the round-trip test
```

## How the round trip stays lossless

Import renames each function (or creates a plain label where Ghidra has no function) and writes a
**machine-readable plate comment** holding everything else from the row:

```
openwow-symbol-db
table: functions
name: CDataStore::GetUInt16
status: named
signature: unsigned short __cdecl(this)
reimpl: ow::net::ByteReader::readU16
notes: ...
```

Export rebuilds each row from that comment, so the TSVs come back byte for byte. Two fields are
not optional, and both exist because the round trip was measured to be lossy without them:

- **`table`** — which TSV the row came from. Deciding with "is there a function at this address"
  instead moves every row whose address Ghidra has no function for into `globals.tsv`. 226 rows
  vanished on the first attempt.
- **`name`** — the name as written in the TSV. Ghidra identifiers cannot contain `?`, `$` or `@`,
  so the RTTI template names (`typeid_?AV?$TSExplicitList@...`) are sanitised on the way in and
  would come back mangled.

Keep the TSV in git and edit it by hand; the Ghidra project is a derived cache. After editing,
run `import` to push the names in and `check` to prove nothing was lost.

## Applying data types

`ImportSymbols.java` also parses `re/types/*.h`. It drives `PreProcessor` and `CParser` by hand
rather than through `CParserUtils.parseHeaderFiles`, which throws on a bad header and loses the
parser messages. Two traps, both hit here:

- the C parser must not see `#include`; the preprocessor has to run first, and Ghidra resolves
  includes only against the paths it is given (see `re/types/include/`),
- `new CParser(dtMgr)` sets `storeDataType = false`, so the types are parsed and then discarded.
  Use the three-argument form.

## Locking

`import` opens the project read-write and takes the project lock **exclusively**: `q` from another
agent fails or blocks while it runs. It takes well under a minute. `export` and `check` open
read-only and are safe to run alongside queries.

## Query.java

Read-only query tool over the same project; see the command list at the top of `Query.java` and
the `tools/ghidra.sh` header. It can now resolve `Script_GetObjectType`, `CDataStore::GetUInt16`
and the rest of the symbol DB by name, because import has been run at least once.