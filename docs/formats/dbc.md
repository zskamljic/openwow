# DBC (WDBC) files

Client database tables in `DBFilesClient\*.dbc`. All 246 files of build 12340 are listed in
`src/db/include/ow/db/dbc_schemas.hpp` with their field count and record size; `ow::db::DbcFile`
(`src/db/include/ow/db/dbc.hpp`) reads them.

## Layout

| Bytes | Content |
|---|---|
| 20 | header: `WDBC`, record count, field count, record size, string block size |
| count × size | records |
| string block size | zero-terminated strings; offset 0 is always the empty string |

Fields are 4 bytes in all but a few files (`owtool dbc columns` says which). A string is an offset
into the string block. A localised string ("locstring") is 17 fields: one offset per locale (16)
and a flags mask; enUS data fills only the first slot.

## How the client reads them

Each table has a generated `WowClientDB<XRec>` with its own copy of the loader, for example
AreaTable's `WowClientDB_AreaTable_Load` (0x00637C50):

1. Open `XRec::GetFilename()` (AreaTable: 0x008A9C50), check `WDBC`, then the column count and row
   size against constants compiled into the loader (AreaTable: 0x24 and 0x90). A mismatch is fatal
   (`"%s has wrong number of columns (found %i, expected %i)"`, error 0x85100079).
2. `LoadRecords` (vtable +0xC, AreaTable: 0x006593F0) allocates the **in-memory** records, which
   are smaller than the disk ones (AreaTable 0x50 vs 0x90 bytes), reads each with the record's
   `Read` and builds an id-indexed pointer table from the min/max id.
3. Read the string block.

`AreaTableRec_Read` (0x008A9C60) reads field by field in disk order. A locstring is read into 17
locals and only the slot for the client's locale (`g_dbLocale`, 0x00C5DE9C) is kept, turned into a
pointer `stringTable + offset`. So the field types live only in this generated code. The files
themselves carry none, and `db::schema` names just the fields our code reads.

`SpellRec_Read` (0x008A65E0) is the largest of these: 234 fields in 936 bytes. Its read sizes are
where `db::schema::Spell` comes from. **Stances and StancesNot are 64-bit** (one 8-byte read each at
0x30/0x38). The layout from before 3.3.5 had them as one dword each, which put every later field off
(speed at 108 instead of 188, the name at 536 instead of 544). After the four locstrings the in-memory record
is 0x100 bytes shorter than the disk one (four pointers instead of 4 x 17 dwords), so in-memory
offsets from the client's spell code must have 0x100 added past 0x220 before they match the schema.

## Column types in our tools

`ow::db::columnTypes` (`dbc_columns.hpp`) decides each column's type:

- **Declared layouts.** ChrRaces.dbc and ChrClasses.dbc are typed field by field (wowdev.wiki's
  3.3.5 layout, matching `db::schema`'s named constants), so a mixed schema cannot print an integer
  as text: the locstrings are all-string columns with an int mask at the 17th slot, and the ids,
  flags and sound counts stay ints even where their values land in the string block (ChrRaces' kId
  values hit block offsets "Hu", flags 12 points into "NORMAL"). Add a table when its columns are
  pinned by the schema's constants or wowdev.wiki. Empty locale slots of a locstring print as `""`,
  not `0`.
- **Everything else infers from the data** (`inferColumnTypes`), from **all** its values:

- **string:** every non-zero value starts a non-empty string in the block (the byte before it is a
  NUL), and the values are not a single small number repeated. Offset 1 always starts a string,
  so a flag column that is always 1 would otherwise look like text.
- **float:** every non-zero value is a finite float with magnitude 1e-6 to 1e8.
- **int:** everything else, including all-zero columns (empty locale slots) and -1.

Checked against the real files: `Item` is all integers, AreaTable's name is a string and its
elevation and ambient multiplier are floats, Spell's speed (field 47) is a float, and its name,
rank, description and tooltip (136, 153, 170, 187) are strings (`tests/dbc_test.cpp`); ChrRaces and
ChrClasses are typed from their declared layouts. Inference is not the client's own table: a column
that is all zeros in this data is reported as int even if the client reads it as a string.

## owtool

```sh
owtool dbc headers               # every file: records, fields, record size, string block
owtool dbc info Map              # one header, with the size check
owtool dbc columns Map           # field index, byte offset, inferred type
owtool dbc dump Map              # "# header" line, then: index<TAB>field0<TAB>field1 ...
owtool dbc dump Map --csv        # fields only, comma-separated
```

Strings are quoted with C escapes (`\"`, `\\`, `\n`, `\t`), so every record is one line with
exactly `fieldCount` fields. Integers print signed. For scripts, use `--csv` (field N is column
N+1) or the text form with `-F'\t'` (field N is column N+2):

```sh
# displayInfoId (byte offset 20 = field 5) of item 25
owtool dbc dump Item --csv | awk -F, '$1==25 {print $6}'      # 1542
```
