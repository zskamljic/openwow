# Add-ons (AddOns.cpp)

How the 3.3.5a client (12340) finds, enables, loads and saves add-ons. Static RE with `tools/ghidra.sh`
(T-0577, 2026-12-08); reimplemented in `ow::ui::AddOnCatalog` (`src/ui/src/addons.cpp`) and `ow::ui::Interface`
(`scanAddOns`, `loadAddOnNow`, `loadStartupAddOns`, `saveAddOns`), the Lua functions in `src/ui/src/game_api.cpp`.
Checked live only on our side (a test script with `addons(true)`, docs/TESTING.md): with the user's install, 45 of its add-ons load at login and their frames show
(DragonUI's unit frames and bar, the minimap buttons); no capture of the original's answers was compared.

## The scan (0x005F8F50, from 0x005F9080 at the realm login)

- `FUN_00404A80("Interface\AddOns\", 0x005F8E80)` walks the **disk index** first, then the archives' listing
  (`SFile_OpenArchiveByName` with the same callback, 0x005F8F30). For each `*.toc` path the callback takes the first
  directory under `Interface\AddOns\` and calls 0x005F86A0 with it, which reads `Interface\AddOns\<dir>\<dir>.toc`
  and skips a name it already knows. So a directory is an add-on when it holds any `.toc` and `<dir>.toc` reads; the
  disk's spelling of a name wins over the archives'.
- The disk index (0x00424690) is built from `DAT_00B32048`, else `"."`: the client's own directory, so a loose file
  is found relative to Wow.exe (`Interface\AddOns\Atlas\Atlas.toc` next to `Data\`). Ours: `vfs::FileSystem`'s loose
  roots are `Data/<locale>`, `Data` and the client directory; `listLoose` lists a loose directory.
- Order: the client's list is in scan order; the disk index's order is Windows' (FindFirstFile; NTFS lists names
  compared upper-cased). Under Wine it is the host directory's order, so ours sorts disk and archive names upper-cased.
  Only LoadAtStart's order depends on it.
- At the end the `LoadWith:` lists are inverted: each named add-on gets the loader in its +0x98 list.

## The TOC (0x005F86A0)

A UTF-8 BOM is skipped. Lines are tokens split on CR/LF (String_NextToken with `"\r\n"`). Only lines starting `##`
count; after the spaces, keys are compared **as prefixes, ignoring case**, in this order (an earlier test wins):

| Prefix | Field | Note |
|---|---|---|
| `Interface:` | +0x1C | leading decimal digits (0x0076F140), 0 without |
| `Title`, `Notes`, `Author`, `Version`, `X-` | metadata (0x005F85D0) | key to the `:`; a `-xxXX` suffix that is one of the nine locales of 0x00AD2FE0 (enUS koKR frFR deDE zhCN zhTW esES esMX ruRU) keeps the line only for the client's locale, key without the suffix; spaces before `:` trimmed; a later line replaces |
| `Revision:` | +0x20 | number |
| `OptionalDep` | +0x38 list | names after `:` split on `" ,"` |
| `RequiredDep`, `Dep` | +0x48 list | (`Dependencies`); GetAddOnDependencies |
| `LoadWith:` | +0x58 list | |
| `LoadManagers:` | +0x68 list | |
| `SavedVariables:` | +0x78 list | |
| `SavedVariablesPerCharacter:` | +0x88 list | |
| `DefaultState:` | +0x2B | exactly `enabled` / `disabled`, else unchanged |
| `LoadOnDemand:` | +0x2C | XML_StringToBool |
| `Secure:` | +0x28 | XML_StringToBool; the add-on goes into CMSG_AUTH_SESSION's list and SMSG_ADDON_INFO's answer |

Title starts as the directory name (0x005F8530 before the lines). The default of +0x2B (no DefaultState line) is set
by the record's constructor, which was not found statically; ours takes enabled, which is what a player sees for a
newly installed add-on. (T-0329's overlay add-on "started disabled", but that overlay had a copied WTF.)

## Enabled (AddOns.txt)

- 0x005F91E0 (character): reads `WTF\Account\<ACCOUNT>\<realm>\<character>\AddOns.txt`, else
  `WTF\Account\<ACCOUNT>\AddOns.txt` (then marks the character's dirty so it is written). Tokens on CR, LF and `"`;
  `Name: state`, anything but `disabled` enabling. `<realm>` is the `realmName` CVar (0x006B0DC0).
- 0x005F7D70 / 0x005F7570: an add-on the character's file does not name is in its DefaultState.
- EnableAddOn / DisableAddOn (0x00511840, 0x00511940 -> 0x005F90B0 with 1 / 0 and the character): set the line,
  any name taken, dirty when it changes. EnableAllAddOns / DisableAllAddOns (0x00511900, 0x00511A00): each add-on of
  the visible list. ResetDisabledAddOns (0x00511A40): reads the character's file again.
- 0x005F76A0 at CGGameUI_Shutdown (0x00528F00) writes each dirty character's file, `"%s: %s\r\n"`.

## Can it load (0x005F7E90) and the reasons (0x00AD17B4)

`LOADABLE MISSING DISABLED BANNED CORRUPT INSECURE DEMAND_LOADED INTERFACE_VERSION INCOMPATIBLE`, in this order:
unknown -> MISSING; the +0x2D guard set (a dependency cycle) -> true; not enabled -> DISABLED; security +0x24 == 2 ->
BANNED; +0x2A -> CORRUPT; interface < 20000 -> INCOMPATIBLE; interface != 30300 (0x765C) and the
`checkAddonVersion` CVar (0x00B2F978, default 1) not 0 -> INTERFACE_VERSION; each required dependency not already
loading must pass this check with LoadOnDemand allowed, its reason going to the second out value (0x005F4C40 prints
`DEP_<reason>`, the deepest one); then, unless LoadOnDemand is allowed, a LoadOnDemand add-on -> DEMAND_LOADED.
INSECURE has no writer here.

## Loading (0x005F80B0)

At most once (+0x18). The check above; +0x18 = 1; the optional dependencies (answers ignored); the required ones (any
false undoes +0x18 and fails). Then a taint section with `Script_taintCurrent` = the add-on's name unless it is
SECURE (+0x24 == 0); a new table pushed; `FrameXML_LoadToc` (each file gets the name and that table as `...`:
FrameScript_RunBuffer 0x00818E50 pushes them when its add-on argument is set); `Interface\AddOns\<n>\Bindings.xml`;
`WTF\Account\<A>\SavedVariables\<n>.lua`, then `WTF\Account\<A>\<realm>\<char>\SavedVariables\<n>.lua`
(0x00818C40); "Loading add-on %s" over the block (debug, or a problem); the MD5 of what loaded against the signed one
(SECURE only); +0x19 = 1; ADDON_LOADED (event 0x1A7) with the name; then each add-on in its LoadWith list.

- LoadAtStart (0x005F84A0, from CGGameUI::Initialize 0x0052A980): in list order, an add-on with LoadManagers becomes
  LoadOnDemand when one of them loads; otherwise 0x005F80B0 without LoadOnDemand allowed.
- LoadAddOn (0x00528920): 0x005F80B0 with LoadOnDemand allowed; true -> `1, nil`; else `nil` and 0x005F7E90's reason,
  `"UNKNOWN_ERROR"` when it gives none.

## Saved variables

- Load (0x00818C40): `luaL_loadbuffer` with chunk `"@<path>"`; a new table set as the chunk's environment; run with
  the taint name "SavedVariables" (0x00D413A8); then every string key of the table is raw-set in `_G`.
- Save (0x005F5620, CGGameUI_Shutdown): creates `WTF\Account\<A>\SavedVariables` and the character's; for each add-on
  with +0x18: no SavedVariables -> the file is deleted; else an existing file is renamed to `.bak` and each name made of
  `[A-Za-z0-9_]` (bytes >= 0x80 pass) is written by 0x00818B50, then a final `"\r\n"`. The per-character file
  alike, and with no per-character names also `WTF\Account\<A>\<realm>\SavedVariables\<n>.lua` is deleted. +0x18 and
  +0x19 are cleared.
- 0x00818B50: `"\r\n" name " = "` then 0x008183A0 at depth 1. 0x008183A0 writes nil, `true`/`false`, `%.16g` (nan
  and inf as `nil --[[ nan ]]` / `nil --[[ inf ]]`), strings quoted with `\"`, `\\`, `\n`, `\r`, `\000` escaped,
  functions as `nil --[[ skipped inline function ]]` (lua_getinfo ">n" never names one that is not running), other
  types `nil --[[ skipped <type> ]]`, a table already being written `nil --[[ skipped recursive table ]]` (the
  registry table 0x00AF5774 is set on entry and cleared on exit). A table: `"{\r\n"`, its `1..#t` values as
  `<tabs>value, -- [i]\r\n`, then lua_next's other string, boolean and number keys as `<tabs>[key] = value,\r\n` (nan
  / inf / table keys as `<tabs>--[[ skipped entry with ... key ]]\r\n`), then `<tabs - 1>}`; `<tabs>` is the depth
  in tabs (a 128-byte buffer).

## Lua (game table 0x00AC80B0)

The add-on argument is a name, or a 1-based index into the visible list (`"AddOn index must be in the range of 1 to
%d"`). The visible list (0x00C2494C, rebuilt by 0x005F79A0) holds the add-ons without +0x29, qsorted by Title, else
name, ignoring case (0x005F7910).

| Function | Address | Answer |
|---|---|---|
| GetNumAddOns | 0x00511200 | the visible count |
| GetAddOnInfo | 0x00511240 | name, Title, Notes, enabled (1/nil), loadable (1 when +0x19, else the check), reason (nil when loaded), security (`SECURE`/`INSECURE`/`BANNED`, 0x00AD17D8) |
| GetAddOnMetadata | 0x00511430 | a metadata value or nil |
| IsAddOnLoaded | 0x00511B30 | +0x18, +0x19 |
| IsAddOnLoadOnDemand | 0x00511A60 | +0x2C |
| GetAddOnDependencies | 0x005179B0 | the required list |
| Enable/DisableAddOn, Enable/DisableAllAddOns, ResetDisabledAddOns | see above | |
| LoadAddOn | 0x00528920 | see above |

Not done: SMSG_ADDON_INFO (T-0626; 0x005F79A0: per Secure add-on, in list order, a state byte (0 BANNED, 2
hidden from the list), key/CRC and URL data, then the banned list): until then nothing is hidden and a Secure add-on
counts as SECURE (what the signature check 0x008165E0 gives the archives' Blizzard add-ons). The glue table's versions
(0x00AC3E00, the character screen's AddOn list: T-0627), the memory/CPU functions (T-0624), and the rest of the API the
install's add-ons call (T-0628).
