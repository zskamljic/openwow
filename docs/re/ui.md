# The UI loader (FrameXML / GlueXML)

How the original client (12340) loads its interface from `.toc`, `.xml` and `.lua` files, and how
`ow::ui` (`src/ui`) does the same. Everything here comes from the binary (addresses below) and was
checked against logs the original client wrote about its own loading. No other project's code or
description was used.

## Verification: the client's own load log

The client writes what it loads to `Logs/GlueXML.log` (glue screens) and `Logs/FrameXML.log` (in
game). Normally the file only holds problems. At a **FrameXML debug level above 0** it lists every
file, every template and every frame created, in order. That makes it an exact oracle:

```sh
OW_FRAMEXML_DEBUG=1 tools/run-original.sh --hook     # glue: Logs/GlueXML.log in the overlay dir
# in game: tools/orig-lua.sh 'FrameXML_Debug(1)' then tools/orig-lua.sh 'ReloadUI()'
owtool ui load 'Interface\GlueXML\GlueXML.toc' --debug 1          > ours.log
owtool ui load 'Interface\FrameXML\FrameXML.toc' --debug 1 --game > ours.log
sed -e 's/\r$//' -e 's/^[0-9/]* [0-9:.]*  //' GlueXML.log | diff - ours.log
```

The level lives at `0x00D3F6BC`. In game, the Lua function `FrameXML_Debug(n)`
(`Script_FrameXML_Debug` 0x0050F830) sets it, but only the in-game Lua table registers that
function, so glue loading can't be switched on that way. The hook's `OW_FRAMEXML_DEBUG` writes the
level before the client starts (docs/re/hook.md).

Results on 2026-10-14 (T-0041). Our logs are not committed, because they list Blizzard's frame
names. Keep them in `.re-cache/ui-oracle/`.

| UI | original | ours |
|---|---|---|
| GlueXML.toc | 683 lines: 31 files, 71 templates, 580 frames, no problems | **identical, byte for byte** |
| FrameXML.toc | 5390 lines: 133 files, 311 templates, 4945 frames | identical, apart from our 17 Lua errors from game API functions we don't have yet (`CreateFrame`, `UnitName`, …) |

Line format: `MM/DD HH:MM:SS.mmm  <message>`, CRLF line endings. Do not log out while a `ReloadUI()` is
still loading. On 2026-10-14 that crashed the client (ACCESS_VIOLATION at 0x00749EEB).

## The load, step by step

**TOC** (`0x00814340`). Skip a UTF-8 BOM, split on `"\r\n"` with empty lines dropped, skip any line
starting with `#` (`## Key: Value` lines are metadata), trim trailing spaces, and load each entry
relative to the TOC's directory (everything up to its last `\`). At the end the block gets its
header, `** Loading table of contents %s`, and goes into the caller's log.

**File** (`0x00813EE0`). Collapse each `dir\..\` (`".."` at `0x00A43DA4`). A `.lua` file
(case-insensitive) runs (`0x00818F60`). Anything else is parsed as XML (`0x00812530`, which logs
`Couldn't open %s` or `Couldn't parse XML in %s` into the *caller's* log). Then the root's children:

| element | what happens |
|---|---|
| `Include file=` | load that file, relative to this one; without `file`: `Element 'Include' without file attribute` |
| `Script file=` / text | run the file (relative), then the element's text as a chunk named `"<path>:<Scripts>"` |
| `Font` | a named font object; without a name: `Unnamed font node at top level` |
| `virtual="true"` (exactly "true", any case) | register a template (`0x00813BE0`): `-- Added virtual frame %s`; `Virtual object named %s already exists`; `Unnamed virtual node at top level` |
| anything else | create a frame (`0x00812FA0`) |

The file's block gets the header `++ Loading file %s`. `.lua` files get no header. Their compile and
run errors go into the log at level 2. Inline `<Script>` errors go to the Lua error handler and never
reach the log. Lua chunks are named `@<path>` (format at `0x00A44880`), so errors read
`Interface\GlueXML\GlueDialog.lua:102: …`.

**Log blocks.** Each TOC and each file collects its own messages: level 0 notes, 1 warnings, 2
errors. When it finishes, the header goes in front and the block is passed up, but only if the
debug level is above 0 **or** the block holds a warning or an error. The `-- Creating` / `-- Added`
lines are only produced at debug > 0. So a normal log shows exactly the files that had problems.

**Creating a frame** (`0x00812FA0`):

1. At debug > 0, log `-- Creating <Element> named <name>` with the name **as written** (`$parentButton`),
   or `-- Creating unnamed <Element>`.
2. Look up the frame type by element name (case-insensitive). If it's unknown: `Unknown frame type: %s`.
3. Parent: the `parent` attribute, or else the first template in the `inherits` chain that has one
   (depth first, with the template recursion guard). An unknown name gives `Couldn't find frame parent: %s`.
   A frame inside `<Frames>` otherwise gets the enclosing frame.
4. Create it, then call its load steps through the vtable (+0x54, then +0x5C; a third call goes through
   the object at +0x20). From what they do:
   - **LoadXML** (`CSimpleFrame` 0x004932C0, ScrollFrame 0x0096B920): apply each `inherits` template
     in order (`Couldn't find inherited node: %s`, `Recursively inherited node: %s`), then the node's
     own attributes and regions. A ScrollFrame creates the first child of its `<ScrollChild>` **here**
     (or warns `Frame %s: Scroll frame created without scroll child`), so the scroll child is logged
     before any `<Frames>` child.
   - **Post-load** (0x00490410, the only caller of 0x0048F400 besides itself): create the child frames (0x0048F400): every template's `<Frames>`
     first (unknown or recursive templates are skipped silently at this step), then the node's own.
     **Then OnLoad**. So children are created, and get their OnLoad, before their parent's OnLoad runs.

`inherits` is a list split on `" ,"` (`0x009EB7EC`). Templates are looked up by name (`0x00812CE0`),
and each one has an "in use" flag that catches recursion (released by `0x00812D20`). Children
inside `<Frames>` are created even when they say `virtual="true"`. Only top-level elements become
templates.

**`$parent`** (`0x0048B540`): a name that *starts with* `$parent` (case-insensitive) gets the name
of the nearest **named** ancestor in place of those 7 characters, or nothing if no ancestor has a
name. Nowhere else in the name is substituted.

**Frame types** are registered by name with a factory. The 13 every UI has come from `0x00813DF0`:
Button, CheckButton, EditBox, Frame, MessageFrame, Model, ScrollFrame, ScrollingMessageFrame, Slider,
SimpleHTML, StatusBar, ColorSelect and MovieFrame. Glue adds ModelFFX (`0x004DB9F0`). The game adds
WorldFrame, GameTooltip, Cooldown, Minimap, PlayerModel, DressUpModel, TabardModel and QuestPOIFrame
(`0x00521040`).

**The parser is Expat** (its error strings are in the exe), so we use Expat too
(`find_package(EXPAT)`). Well-formedness errors then match.

## The Lua shim

Right after the C libraries, the client runs a Lua shim embedded as source in the exe (the
`compat.lua` named in docs/re/lua.md). It defines global aliases: `tinsert`, `tremove`, `sort`,
`wipe`, `getn`, `foreach`, `foreachi` from `table`; `abs`, `ceil`, `floor`, `max`, `min`, `mod`
(`math.fmod`), `sqrt`, `random`, … from `math`; `format`, `strfind`, `strsub`, `gsub`, `strlower`, …
from `string`; `PI`; and **degree-based** `sin`, `cos`, `tan`, `asin`, `acos`, `atan`, `atan2`. It
also adds `string.trim`/`split`/`join`/`replace` (the client's `strtrim`, … helpers). `ScriptVm`
registers the same names with its own code (`src/ui/src/script_vm.cpp`). `GlueDialog.lua` already
calls `format` at load time, so the GlueXML log does not match without it.

`foreach`, `foreachi`, `getn`, `maxn` and `setn` are **stock Lua 5.1.5** (`ltablib.c` still has
them); `removemulti`, the client's own, is in `ow_table.c` since T-0084 (docs/re/lua.md).

## The native 2D layer and the interim front end (T-0117)

Alongside the FrameXML road there is a small hand-built 2D layer in `ow::ui`, so the client can draw
something before the real widget engine (T-0113/T-0114) exists:

| piece | what it is |
|---|---|
| `ow::ui::Draw2d` | one pipeline for solid boxes, lines, text and images, drawn in the order they were asked for: a fixed per-frame vertex buffer (4096 quads), an R8 atlas holding every font's glyphs plus one opaque texel for the solid shapes, and up to 256 images (`addImage`, one descriptor set each: the HUD's spell icons, T-0148). The vertices are split into a draw call wherever the texture changes; a fragment push constant tells the shader whether the texture is coverage (the atlas) or colour (an image) |
| `ow::ui::Font` | FreeType-backed glyph atlas for a TTF from the VFS (`Fonts\FRIZQT__.TTF`), white glyphs, tinted by vertex colour; `measure()`/`lineHeight()` |
| `ow::ui::TextField` | text buffer with an optional mask, a max length and control-byte filtering (Tab/Enter belong to the screen, not the field) |

`ow::ui` therefore links `ow::gx` publicly and FreeType privately (`find_package(Freetype)`), see
docs/ARCHITECTURE.md. It is deliberately input-agnostic: the caller feeds it SDL events.

The interim native front end (`ow::app::FrontEnd`, `src/app/screens.cpp`, with its character preview, T-0117 and
T-0119) was retired in T-0361: a bare `openwow` shows the GlueXML login and character screens
(`ow::app::GlueScreen`, "Model frames" and the glue sections below); `--login USER:PASS` still goes straight into
the world, and `--glue-type` replaces `--ui-step` for unattended captures. The native screens always listed the
realms; the glue path connects to the realmlist/`--realm` default (the realm list is T-0288/T-0290's tier).

**In-world HUD (T-0122):** `ow::app::Hud` (`src/app/hud.{hpp,cpp}`) uses the same layer once we are in the
world online: our frame and the target's (name, level with `+` for elites and `??` for bosses, health, power),
a ring at the target's feet, and unit names as the client's default CVars choose them. Left or right click
targets the unit under the cursor (a press that didn't drag; a click on nothing clears), Tab / Shift-Tab cycle
the enemies in reach as the client does, Escape clears the target before it quits. `--tab-after S` presses Tab
once for unattended captures. The rules are in docs/re/targeting.md; the frames themselves are stand-ins for
FrameXML's PlayerFrame/TargetFrame (T-0113/T-0114). `Draw2d::line` was added for the ring.
The spell bar (T-0126) shows each slot's and each aura's icon: `ow::app::IconCache` reads SpellIcon.dbc's
`Interface\Icons\*.blp` the first time it is drawn (`world::loadBlpImage`, the texture cache's own BLP
upload) and keeps it in the Draw2d. Auras are rows of icons with the time left under them and the stack count
in the corner, a red border on a harmful one (the client's DebuffTypeColor border, in one colour for now).

## The script model (T-0113)

Everything here was read out of `Wow.exe` by claude-opus-5.5 (2026-10-15) and verified against the
shipped GlueXML by the T-0113 rewrite; `ow::ui::FrameScript` implements it
(`src/ui/src/frame_script.cpp`, `frame_methods.cpp`, `glue_api.cpp`).

### Handler compilation

`CSimpleFrame::LoadScripts` @ `0x0048FEF0`, once per `<Scripts>` child of a frame:

- The slot is looked up with vtable `+0x0C` `GetScriptByName(name, &fmt)`, the default `fmt` being
  `return function(self) %s end`. An unknown name logs `Frame %s: Unknown script element %s`.
- The chunk is compiled **once per XML node** (cached in the node, `piVar1[0]`), its chunk name is
  `*:%s` (`0x009EB83C`), built with `snprintf` and `0x008190C0`; a compile error is logged at level 2
  as `%s`.
- `function="X"` compiles the *global* `X`; a missing one logs
  `Frame %s: Unknown function %s in element %s` and clears the slot. Empty text with no function
  attribute also clears the slot.

### The handlers each type has

Base `CScriptObject` @ `0x00816830`: `OnEvent(self, event, ...)`; `Frame` @ `0x0048E680`:
`OnLoad`, `OnSizeChanged(w, h)`, `OnUpdate(elapsed)`, `OnShow`, `OnHide`, `OnEnter`/`OnLeave(motion)`,
`OnMouseDown`/`OnMouseUp(button)`, `OnMouseWheel(delta)`, `OnDragStart(button)`, `OnDragStop`,
`OnReceiveDrag`, `OnChar(text)`, `OnKeyDown`/`OnKeyUp(key)`, `OnAttributeChanged(name, value)`,
`OnEnable`, `OnDisable`. Then `Button` @ `0x0096F200` (`PreClick`/`OnClick`/`PostClick(button, down)`,
`OnDoubleClick(button)`, in three vtables), `EditBox` @ `0x009628F0`, `Slider` @ `0x0096BCA0` and
`StatusBar` @ `0x00961630` (`OnValueChanged(value)`, `OnMinMaxChanged(min, max)`), `ScrollFrame`
@ `0x0096B0B0` (`OnHorizontalScroll(offset)`, `OnVerticalScroll(offset)`,
`OnScrollRangeChanged(xRange, yRange)`; below), `ColorSelect` @ `0x0096DC50`,
`SimpleHTML`/`MessageFrame` @ `0x00978610` (hyperlinks),
`ScrollingMessageFrame` @ `0x00969040` (+ `OnMessageScrollChanged`), `GameTooltip` @ `0x0061A280`,
`MovieFrame` @ `0x0095DB80`, the model family @ `0x0095F420` (`OnUpdateModel`, `OnAnimFinished`, five
vtables), animation groups @ `0x00497800` and animations @ `0x00497500`.

### Running a handler

`FrameScript_RunScript` @ `0x00819EA0(ref, object, nargs, taint, isEvent)`: it saves the globals
`this`, `event`, `arg1..argN`, sets them, calls `pcall(fn, self, args...)` with the securecall error
handler, and restores them. **So a handler sees `this`/`self` and `event` as globals, not parameters** -
which is why GlueXML's `function(self)` style handlers work at all. The `argN` names are written into
one static buffer (`0x00AF57F4`: `"arg"`, then one digit stored directly or two through `VsnprintfBuf`),
so the client allocates nothing per call; ours builds them in a stack buffer for the same reason, and
because a metamethod on `_G` can raise and `longjmp` past anything with a destructor.

### Who owns a handler

The client compiles a `<Scripts>` element once and caches the function in the XML node (`0x0048FEF0`), so
every frame a template makes runs the same function. Ours keeps that cache in the loader, but each frame
holds a registry reference **of its own** to it: `SetScript`, `HookScript` and a later `<Scripts>` element
release the frame's old reference through `FrameScript::setHandler`, and that must never free a
function another frame still runs (it did before T-0153: `FA:SetScript("OnShow", nil)` freed FB's handler,
and the next `luaL_ref` reused its slot).

### Changing the tree from a handler

Handlers may create frames, register events and reparent frames while the tree is being walked:
`OnShow`/`OnHide` reach the children the frame had before its handler ran (and still has), and events
go to a copy of the registered list. `SetParent` refuses a loop as the client does (`Script_SetParent`
@ `0x0049CBD0` walks up from the new parent): `"%s:SetParent(): Would create a loop parenting to %s"`,
raised through `luaL_error` (`0x0084F280`). The same function serves FontStrings and Textures (T-0473): one
moves to the new frame's regions (shown, drawn and faded with it, in its layer); nil raises "%s:SetParent(): Cannot
set a 'nil' parent for fonts or textures" (measured). QuestInfo_Display moves QuestInfoTitleHeader and the other
texts into QuestLogDetailScrollChildFrame this way.

`CreateFrame` needs the XML loader, which applies the templates: the loader registers itself as the
`FrameScript`'s `FrameFactory` and withdraws when it is destroyed, so a running UI keeps its loader;
without one, `CreateFrame` raises `"CreateFrame: couldn't create a <type>"`.

### Delivering events

`FrameScript::fireEvent` looks the event up in an index (event name, case-insensitive → frames in
registration order) that `RegisterEvent`/`UnregisterEvent`/`UnregisterAllEvents` keep in step with each
frame's own list. It delivers to a copy of the list, so a handler that registers or unregisters frames
changes the next event, not the one in flight. The order between frames is ours: the client's
dispatch (its event table and the order it walks it) has not been read yet.

### The frame's Lua table

`Script object` @ `0x00819880`: on the first reference the object gets a table with `t[0]` =
`lightuserdata(this)` and the type's metatable (vtable `+8`), and a registry reference at `obj+8`. The
global `name` is set **only when it is currently nil**, so a frame never overwrites a global that
already exists.

`FrameScript_Initialize` @ `0x00819BB0` loads the libraries and the base table @ `0x00A443A8`
(`setglobal`, `seterrorhandler`, ...), then `compat.lua`. The glue init @ `0x004DA5F0` registers
`0x0081AC70`, `0x0060A120` (with `0x00AD2184`), `0x0081B870` (`CreateFrame`), the glue API table
@ `0x00AC3E00`, `0x004E2570`, `0x004DFD00`, `0x004DE4D0`, `0x00985EA0`, `0x00550080`, `0x0054EC00`.

Per-type method tables: Region/ScriptRegion `0x00AC1480`, Frame `0x00AC1550`, Texture `0x00AC1028`,
FontString `0x00AC1118`, Font `0x00AC1818`, Button `0x00B2D418`, CheckButton `0x00B2D3E4`,
EditBox `0x00B2D210`, ScrollFrame `0x00B2CE90`, Slider `0x00B2CE20`, StatusBar `0x00B2CDB8`,
Model `0x00B2CB10`, ScrollingMessageFrame `0x00B2CEE0`, MessageFrame `0x00B2D068` (corrected T-0329: the
`0x00B2CEE0` table has ScrollUp, SetMaxLines, ...; docs/re/chat-frame.md), SimpleHTML
`0x00B2D150`, ColorSelect `0x00B2CD50`.

### What our glue API answers, and how honestly

The video and sound panels are the only GlueXML Lua that calls functions we had to invent an answer
for, and each is documented at its definition in `glue_api.cpp`: `GetScreenResolutions` and
`GetRefreshRates` need the display's mode list (SDL, app layer), so they offer the window's own mode;
`GetMultisampleFormats` is our swapchain (32/24/0); `GetCVarDefault` answers with the current value
because we do not model a CVar's registration-time default; the sound driver list has one output driver,
"System Default", because the panel needs an entry to select and there is no sound device yet (T-0127).
`MISSINGCVAR <name>` goes to the log as a warning.

The login screen's own calls (T-0239) answer as the original does at its defaults, checked live:
`ShowChangedOptionWarnings` nil (so ChangedOptionsDialog hides itself), `IsSystemSupported`,
`IsScanDLLFinished`, `IsPlayerResolutionAvailable` 1, `GetVideoCaps` 1,1,1,1,1,16,1, `GetGamma` 0,
`GetTerrainMip` 1. The agreements are answered as accepted (`EULAAccepted`, `TOSAccepted` 1; the three the
3.3.5a glue only shows behind a flag nil): the client keeps them in the readEULA/readTOS CVars, and openwow
shows none of Blizzard's. `GetServerName` is the `realmName` CVar. `SetCurrentScreen` records the screen
(`FrameScript::environment.currentScreen`; the client also loads its background model there, 0x004DC000);
`PlayGlueMusic`, `PlayGlueAmbience` and `StopGlueAmbience` check their arguments and play nothing. A
slider has `Enable`/`Disable`/`IsEnabled`, a status bar has not.

**After the load the client fires `FRAMES_LOADED`** (glue event 22, the table at 0x004DBC70): GlueParent
answers it with `LocalizeFrames()`, which places the rating texture. Then `SET_GLUE_SCREEN login`.

## How many frames? (measured against the original, T-0146)

Measured 2026-10-19 at the login screen, with the original client under Wine and the hook
(`tools/run-original.sh --hook` + `tools/orig-lua.sh`) against our own load
(`owtool ui load 'Interface\GlueXML\GlueXML.toc' --list-frames`, which is what the option exists for).

| | original | ours |
|---|---|---|
| `GetNumFrames()` / our frames | **1018** | **846** (874 at the time of the measurement, see below) |
| regions (Texture, FontString) | 1224 | 2128 (978 named, 1150 unnamed) |
| `Font` objects | 76 | 0 (T-0114) |
| per type | Button 479, Frame 295, CheckButton 83, Texture 768, FontString 456, Model 86, ScrollFrame 17, Slider 37, SimpleHTML 11, EditBox 8, MovieFrame 1 | |

`GetNumFrames()` is the original's own count; the per-type numbers come from walking the globals: a
frame or region is a table with `[0]` set (the script object, per `0x00819880`), and `GetObjectType()`
names the type. That walk finds 1093 non-region objects, which is 1018 plus the 76 `Font` objects (a
`Font` is not a frame) plus one frame whose global name was already taken.

**The frame names, compared one by one: we create nothing the original does not.** Our 846 frames and
978 named regions are a strict subset of its list. What we are missing, 495 names in all:

- **264** `AudioOptionsFrameCategoryFrame*` / `VideoOptionsFrameCategoryFrame*` - the client's own
  option-category widgets. Ours has 40 of the family (about 20 per category for the two categories the
  shipped Lua registers); the client has 264. **The shipped GlueXML Lua cannot be the source**: it has
  exactly two `OptionsFrame_AddCategory` call sites (`AudioOptionsPanels.lua:122`,
  `VideoOptionsPanels.lua:69`), and in the original itself `AudioOptionsFrame.categoryList` holds **1**
  entry and `VideoOptionsFrame.categoryList` **2**. So the extra categories are registered by the
  client's own C++ glue code, which we do not implement.
- **154** extra `DropDownList1*` rows (we have 47): the drop-down lists only have rows for the entries
  the API returns, and our glue API answers with one resolution, one refresh rate, one multisample format
  and one output driver (see above). At the measurement GetRefreshRates still offered a fixed list of
  eight, whose drop-down was the longest: 28 more rows, 874 frames (T-0154 made it the window's one rate). This is the documented cost of the stubs, not a structural difference.
- **76** `Font` objects (`GlueFont*`, `NumberFont*`, `SystemFont*`, `OptionsFont*`, the realm fonts):
  the client's font manager builds them from the `<Font>` definitions; we do not create Font objects at
  all (T-0114).

So the glue half of the UI (the XML tree, the templates and every `<Scripts>` handler) is a faithful
subset, and the gap is the client's native option panels plus fonts - both of which T-0114 covers.

## Layout (T-0114)

Frames and regions are both layout objects (the client's CLayoutFrame): up to nine points, an explicit size
and, for frames, a scale. `ow::ui::layoutRect` (`src/ui/src/layout.cpp`) resolves them the client's way.
A `LayoutPass` resolves each object once and keeps the result and its in-progress mark on the object, as the
client keeps its per-edge flags there, so it allocates nothing; a draw collect is one pass, a script getter
one pass per call (T-0225).

**From XML** (CLayoutFrame::LoadXML, 0x0048B2D0), for each node in inheritance order:
- `<Size>` goes through the dimension reader 0x00815740: `x=`/`y=` on the element, or on an `<AbsDimension>`
  child; an absent value is 0, so `<AbsDimension x="10"/>` also sets the height to 0. Without a child the
  element only counts when it has a `y=`: `<Size x="5"/>` sets nothing. (`<RelDimension>` is read raw; the
  3.3.5a GlueXML has none, and we warn "Unknown child node" for it.)
- `<Anchors>`: each `<Anchor>` is a SetPoint (0x0048A260) on top of the points already there, so a
  template's stay. `relativePoint` defaults to `point`; `relativeTo` resolves `$parent` against the object's
  parent; the offset comes from `<Offset>` or the `<Anchor>` itself (its `x=` counts even without a `y=`).
  Warnings: "Invalid anchor point in frame: %s", "Couldn't find relative frame: %s", "Frame anchored to
  itself: %s".
- `setAllPoints="true"` is SetAllPoints(parent), but only without `<Anchors>`; with them the client logs
  "SETALLPOINTS set to true in frame with anchors (ignored)".
- Once a region is loaded, a **Texture without points fills its frame** (0x004830E0) and a **FontString
  without points sits on its frame's LEFT, RIGHT or CENTER** by `justifyH` (0x004836D0). Lua's
  CreateTexture does not do this (checked live: 0 points).
- A scroll frame pins its scroll child's TOPLEFT to its own (the original's `GetPoint(1)`; the range,
  offset and clipping rules are in "ScrollFrame scrolling" below).

Coordinates are stored as `x / (g_ac0cbc * 1024) * g_ac0cb4` (0x0047BFE0, 0x0047C070) and converted back
by the getters, without rounding: that is all the 514.4001s in the original's answers are.

**The rectangle** (0x004893C0) is computed edge by edge - left 0x004892A0, bottom 0x00489100, right
0x00489070, top 0x00489330 - in screen units, with 0x00AC147C as "unresolved". An edge is the first set
point on its side (left: TOPLEFT, LEFT, BOTTOMLEFT; lists at 0x009EA83C..0x009EA874), placed on the
relative's rectangle plus the offset times the object's effective scale. Failing that (0x00488BE0): the
other edge minus the size (when the size is not 0), else the centre minus half the size, else - no size -
the centre mirrored from the other edge. A frame with clamp-to-screen (flag 0x1000) is then pushed back
inside its insets (T-0504: applied by our moving capture too, using SetClampRectInsets). Getters divide by the
effective scale (scale times every ancestor's; a region uses its frame's).

**The size**: GetWidth (0x0049D3B0) returns the explicit width; only when that is 0 does it resolve the
rectangle. A Texture's SetTexture gives it its image's size synchronously (checked live: a 16x16 file reads
16 at once, a second file replaces it, SetWidth overrides only the width), and that size completes the
anchors like an explicit one. **FontStrings measure their text** instead: an empty one answers 1x1 even
with three points (below, "Fonts").

**Checked against the original** at the login screen, 1920x1200 (1228.8 x 768 UI units): every named
object's GetLeft/GetBottom/GetWidth/GetHeight from `tools/orig-lua.sh -f` (in slices of 50 names; the
script waits for the snippet's end marker since T-0218, before which long outputs came back cut) against `owtool ui load 'Interface\GlueXML\GlueXML.toc' --screen 1228.8
768 --lua <file.lua>` running the same script. After T-0114, 1353 of 2242 agreed within 0.02. With the fonts
(T-0217; `--pixels 1200 --event SET_GLUE_SCREEN login`), 2020 do; with the login screen's glue API
(T-0239; `--event FRAMES_LOADED '' --event SET_GLUE_SCREEN login`, no Lua errors left), 2045. Of the rest:
- 189 objects are created at run time;
- 4 are Model frames: their rectangles agree, and their GetWidth/GetHeight answer their model's box (see
  "Model frames" below; ours agree since T-0242);
- 3 depend on the machine: AccountLoginRealmName (the original's install has a realmName), the master
  volume's "21%" (set from Sound_MasterVolume, which our CVars lack) and DropDownList1, last filled with the
  original machine's four sound output drivers.

## ScrollFrame scrolling (T-0479)

Static RE only (no original-client run in this session). `CSimpleScrollFrame` keeps its state on the
frame at `+0x20`: scroll child `+0x2A0`, horizontal and vertical ranges `+0x2A4` / `+0x2A8`, offsets
`+0x2AC` / `+0x2B0`, a range-dirty flag `+0x29C`, frame scale `+0x7C`, and the handlers
`OnHorizontalScroll` `+0x2B4`, `OnVerticalScroll` `+0x2BC`, `OnScrollRangeChanged` `+0x2C4`. Its Lua
method table is `0x00B2CE90` and its script-object handlers are registered at `0x0096B0B0`.

**The range.** `Script_UpdateScrollChildRect` (`0x009727B0`) only sets `+0x29C = 1`. The work happens
in the frame's layer update `0x0096B5A0`: when the flag is set and `FUN_00489230` (GetRect, the
`{bottom, left, top, right}` at layout `+0x44..+0x50`) succeeds, it calls `FUN_0096B4C0` with the
frame's width and height in screen units. That helper calls the child's GetRect (vtable slot `+0x64`)
and stores, in rect units:

```
horizontalRange = max(0, childWidth  - frameWidth ) / frameScale
verticalRange   = max(0, childHeight - frameHeight) / frameScale
```

It calls the range-changed handler when either answer differs from the old one by at least the
`2^-20` at `0x009F1224` (`FUN_0096AFD0` converts both through DDC before invoking it). Our
`updateScrollChildRect` works in UI units directly, so the DDC round trip (getters
`0x009726F0`/`0x00972750`, setters `0x00972490`/`0x00972560`) is implicit. An XML `<ScrollChild>`
sets the flag when it is loaded (`0x0096B961`); the draw collect consumes it as the layer update
does. Neither Lua `UpdateScrollChildRect` nor the Lua getters consume it: the call only sets the
flag and the getters only read the cached ranges (T-0510). A script that queries the range in the
same tick as a child resize therefore sees the *previous* answer; a hidden frame has no layer
update at all. FrameXML's `HybridScrollFrame_Update` resizes the child on `QuestLog_Update`, so
opening the quest log with five entries reports range 0 in the original before its first drawn
tick, then 17.00005 (child 352.0000157, frame 334.9999996).

**The offsets.** `SetScrollChild` (`0x00972210` -> `0x0096B3A0`) reparents the child, calls
ClearAllPoints (`0x0048A510`) and pins its TOPLEFT to the scroll frame's TOPLEFT with offsets
`(-horizontal, +vertical)`, then marks the ranges dirty. Every offset change (`0x0096B440`,
`0x0096B480` -> `0x0096B1C0`) repeats that ClearAllPoints/SetPoint pair and fires the matching
handler. Positive vertical scroll lifts the child; positive horizontal scroll shifts it left. The
setters ignore a change smaller than `2^-20` but **do not clamp** to the range - clamping is the
slider's `SetValue`. `GetHorizontalScroll`/`GetVerticalScroll` (`0x00972630`/`0x00972690`) read the
offsets back through DDC.

**The clip.** `FUN_0096B9A0` registers a frame-render callback `FUN_0096B610`. It reads the scroll
frame's own rectangle (`FUN_0048F890` reads the cached layout rect at `+0xE4..+0xF0`, the same source
as `FUN_00489230`), intersects it with the viewport (`FUN_00408070` reads the DDC rect, and
`FUN_0047BFF0`/`FUN_0047C020` convert between rect and screen units), and sets that scissor for the
duration of the child's render callback (restoring the old one afterwards). The child is not
measured for this: its rectangle may hang outside the scroll frame, and the scissor stays the
scroll frame's. Our `DrawItem::clip` carries the viewport-clamped rectangle in screen units:
`GlueRenderer` drops an item with an empty clip, cuts textured quads to a partial one without moving
the texture beneath the visible pixels, and drops glyphs whose quads fall outside it. FontStrings
keep their full rectangle for wrapping and justification.

**Not covered here:** the host's Minimap/Model painters are not clipped (no scroll frame in the
shipped GlueXML uses one). The ranges and clipping are covered by doctests; the range timing was
compared against a running original for T-0510 (open quest log with five entries: 0 before the
draw, 17 after), but the draw-time callback order has only been checked by static RE.

## Fonts (T-0217)

**Font objects** (`<Font>` at the top level, `virtual` or not, become Lua objects of type "Font") and
FontStrings read their font the same way (orig: 0x00497070):
- `inherits` copies a font object, with "Couldn't find inherited font: %s" when there is none;
- `font=` needs a `<FontHeight><AbsValue val=/>`, else "Font %s: Missing font height in %s element";
- `outline=` (NORMAL, THICK), `monochrome=`, `spacing=`, `justifyH=`, `justifyV=` and `<Shadow><Offset>`
  are read as well.

A button's `<NormalFont style=>` gives its ButtonText that font, and a button's `text=` is its ButtonText's.
`SetFont`, `GetFont` (file, height, "OUTLINE", "THICKOUTLINE", "MONOCHROME"), `SetFontObject` (with the
client's messages), `GetFontObject`, `SetJustifyH/V`, `SetSpacing`, `SetShadowOffset` and `SetTextHeight`
work on both.

**A FontString's size** is its text's, measured as the client's font engine measures it, unless it has a
width or height of its own (orig: 0x00483F30, 0x00484080). It is never below 1, so an empty string is 1x1.
With a width of its own, the text wraps to it. Wrapping uses the width its anchors resolve to, though: the
character screen's `CharSelectRealmName` has `<Size x="1"/>` and LEFT/RIGHT anchors, so `GetWidth()` answers
1 but a realm name with a PvP suffix is laid out across the whole box on one line (T-0469).

**The measurement** (`ow::ui::FontMeasure`; orig: FUN_006C1430, FUN_006C8CC0, FUN_006C22F0). Everything is in
whole pixels:
- The pixel height is the font height times the screen's pixels per UI unit, rounded (FUN_006C0B20), and
  at most 32: the glyph cache's size, font `+0x24C`.
- Glyphs are FreeType outlines loaded **without hinting**: load flags 0x208A, NO_HINTING | NO_BITMAP |
  PEDANTIC | LINEAR_DESIGN. The hinting interpreter therefore plays no part, and our FreeType gives the
  client's numbers.
- A glyph's advance is `(horiAdvance >> 6) + 1`. Its left bearing is `ceil(horiBearingX / 64)` (FUN_0088CF60).
  Its bitmap width is its outline box rounded out; an empty glyph (a space) is `(px + 3) >> 2`.
- One line: the pen starts at the shadow's x offset in pixels when that is positive (a FontString passes its
  shadow, `+0x10C`) plus the outline's start, 2 for NORMAL and 4 for THICK. Every glyph but the last adds its
  advance (one more for THICK) and its kerning with the next. The last adds its bearing and its bitmap width
  plus the outline.
- Kerning (FT_Get_Kerning, unscaled, FUN_006C3D40) counts only when negative, and per pair in whole pixels,
  rounded towards zero: pairs under a pixel change nothing, and "10" at 23 pixels (−1.77) loses one.
- Lines are the pixel height apart, plus the spacing rounded up (1.5 is 3 pixels at 1200 lines, 2 is 4). The
  widest line is the width. Wrapping (T-0303) scans glyph by glyph rather than by words: it remembers the
  last legal break and, when the next glyph would overflow, ends the line there; with no remembered break
  it hard-splits inside the word. The break predicate is FUN_006C02F0 @ 0x006C02F0: a break is admitted
  before whitespace, `|`, CJK code points and after `-`, `;`, `/`, but **not** after `.` or `:`. The caller
  0x006C7B10 sets its byte flag once before the line loop; FUN_006C1D40 @ 0x006C1D40 updates the remembered
  break only when that flag is set (or a break was already remembered), and a hard split clears the flag to
  `(flags >> 6) & 1`. The client's cap is rounded in pixel space (FUN_0088CF60), which costs one UI unit
  at 530; with that correction all nine EULA block-36 URL variants agree with the original. Anchored
  FontStrings reporting `<Size x="1"/>` still use the old word-only fallback (T-0114).
- Back in UI units: pixels / pixels per unit.

**A FontString's effective scale (T-0478).** The client gives the GX font its height *times the FontString's
effective scale* when it makes it: `CSimpleFontString_SetFont` (0x00483750) calls `GxuFont_Create(file, flags,
height * +0x7C)`, where `+0x7C` is the region's own scale times every ancestor's (`Script_GetEffectiveScale`
0x0049F790 reads the same +0x7C at the top). `GxuFont_HeightToPixels` (0x006C0B20) then rounds that by the
screen's pixel height and `CGxFont_SetPixelSize` (0x006C22F0) caps it at 32. So at uiScale 0.9 a 10-unit
font is rasterised at 14 pixels, not 16 — the drawn glyphs are ~11% smaller. Measurement does the mirror
image: `CSimpleFontString_GetStringWidth` (0x00483E80) and `GetStringHeight` (0x00483FA0) call
`GxuFontGetTextExtent` (0x004BDCD0) / `FUN_004BDD80` with height, spacing and shadow all multiplied by
`+0x7C`, then divide the answer by `+0x7C` — the reported size is in the font's own, unscaled UI units at
any scale. The edit-box prefix width (0x00482380) and the wrapping pass (0x00483A40) use the same rule.
Our `ow::ui::fontPixelSize` and `FontMeasure::measure/layout` take `pixelsPerUnit * scale` for the raster;
the drawing divides the screen wrap width by the scale first and `TextSizeFn` passes the scale through so
`GetStringWidth/GetStringHeight` keep answering unscaled units. Glue screens (scale 1) are unchanged.

**Effective alpha (T-0599).** `Frame:GetEffectiveAlpha()` is `Script_GetEffectiveAlpha` @ 0x0049F900: the
object's own alpha byte (+0xBC) times its parent's effective alpha byte (+0xBD), returned as a 0..1 number
(the 1/255 factor is the double at 0x009ECE88; colour getters use the float 0x3B80806E). `CSimpleFrame_SetParent`
(0x004911B0) keeps +0xBD = `(parent +0xBD * parent +0xBC) / 0xFF` (0xFF at the root), so the product is
truncated to a byte at each level. Our alphas are floats and multiply without that per-level byte rounding.
`IsRaidLeader()` is `Script_IsRaidLeader` @ 0x00573A60: 1 when the local player's guid equals the group leader
guid at 0x00BD1968, nil otherwise (the same comparison as `IsPartyLeader` 0x0052CCD0; 0x00BD1990 is the old
leader used by IsReal*).

**How it was checked.** The prototype formula against the original's GetWidth on 291 glue FontStrings left a
constant 3 pixels. Grouped by font, it was 1 + round(shadow x in pixels): 1 with no shadow, 3 with a shadow
of 1, 4 with 2. That is the shadow in the pen, plus the bearing's ceil. The few cases still 1 pixel off were
all strings with a kerning pair stronger than a pixel. Tests: `tests/ui_font_test.cpp`, which needs the
client data for the measured strings.

**The plural escape (T-0488).** `FUN_006BD5A0` (0x006BD5A0) only scans one UTF-8 character at a time and
knows `|c`, `|r`, `|n`, `|H`, `|h`, `|T`, `|t` and `||`; the `|4` form is resolved before it, when text is set:
`FUN_00483910` (0x00483910, from `Script_SetText` 0x0048D780 and `Script_SetFormattedText` 0x0048D800)
calls `FUN_00482110` (0x00482110) with its flag. That pass accepts `|` followed by a digit (number by
`FUN_0076F0D0`, 0x0076F0D0, an atoi) and dispatches `|1`..`|4` to 0x00481A00, 0x00481C80, 0x00481E90 and
0x00481FC0. The `|4` rule, from `FUN_00481FC0` (0x00481FC0) and its selector `FUN_00817D10` (0x00817D10):
- `|4` needs a non-digit after the `4`. `n` is the last run of ASCII digits *before* the bar; a sign is
  not read, and non-digits only end the run, so `"-1 |4Second:Seconds;"` picks the singular (n = 1).
- The 0-based form index comes from the locale `DAT_00D3F7A0` (set by `FUN_00817D00`, 0x00817D00):
  locale 0 (enUS, ours) `n != 1`; locale 1 `1 < n`; locale 2 (three forms) `n % 100` in 11..14 -> 2,
  else `n % 10 == 1` -> 0, 2..4 -> 1, 0 or 5..9 -> 2; any other locale -> 0.
- The client skips that many `:` separators after `|4` (`;` or the end stops the search), drops leading
  spaces, copies the chosen form up to the next `:`, `;` or end, and discards the rest of the escape
  through `;`. A form that is missing copies nothing; without a `;` the copy still ends at the string's
  end. The rewritten text is scanned again, so escapes inside a chosen form still apply.

Our `ow::ui::resolvePluralText` applies that rule (enUS only: our UI environment is `"enUS"`) at text-set
time, like `0x00483910`, so `FontString:GetText()` answers the stored, resolved text (T-0507; the Lua
`SetText`/`SetFormattedText` binders call it). `ow::ui::splitText` also applies the rule at layout and
measurement time, including the glyph count behind `SetAlphaGradient`; locales 1, 2 and other, and the
`|1`/`|2`/`|3` passes, are not implemented. The addresses above and the exact rule are from the
`0x00481FC0` decompile and the `0x00817D10` decompile/disassembly recorded in the T-0488 session log.

Not done: `|T` textures in text, `nonspacewrap`/`indented`, the vertical justification and the monochrome
bitmap widths (no glue font uses them); kerning for THICK (unchecked); fonts other than FRIZQT__ (none were
compared).

**Glue glyph rasterisation (T-0389).** The client does not bake a character range: `FUN_006C3FC0` (0x006C3FC0)
looks a code point up in a hash map (`FUN_006F6020`) and calls `FUN_006C2480` -> `IGxuFontGlyph_Render`
(0x006C8CC0) only on a miss. It keeps an eight-entry per-font cache at +0x18C (0x18 bytes a glyph) in front of
its shared glyph store (`FUN_006C9D90`); `FUN_006C3710` clears both when a font is resized or recreated. Our
Draw2d atlas is baked once before `build()`, so rather than a mid-frame GPU upload we bake every code point the
font maps (unhinted, load flags 0x208A): FRIZQT__.TTF maps 252, including U+0160/0161 (Š/š), U+0141/0142
(Ł/ł), U+017D/017E (Ž/ž) and four Greek symbols, but not `ą`, `ę`, `ż` or Cyrillic (the client skips those too).
At 1200 screen lines the loaded GlueXML asks for 14 font/size/outline combinations and FrameXML for 25; all fit
the fixed 2048x2048 R8 atlas (4 MiB on the CPU and 4 MiB on the GPU), and `GlueRenderer::prepareFonts` logs how
many texels are used. A font with a far larger cmap would need a growing atlas (follow-up).

### SetAlphaGradient (T-0473)

`FontString:SetAlphaGradient(start, length)` (`0x0048D0F0`) keeps both as shorts (+0x11C/+0x11E, `0x00482230`) and
hands them to the string's text object (+0xFC) when it has one (`0x006C78F0`, +0x68/+0x6C the values it took). That
walks the glyphs' vertices, four a glyph: before `start` x 4 the colour's alpha, then a step of alpha / length
(rounded to even) off on each odd vertex down to 0, and from (start + length) x 4 what is left. Lua gets 1, or nil
when the text object answers 2: a negative value, or `start` at or past its glyphs. Measured on the original: the
text object exists only once the string has been drawn since its last SetText (a hidden or new string answers 1);
spaces count as glyphs, line breaks and colour codes do not ("Hello world" 11, "x\ny" 2); a repeat of the values it
took last answers 1 ("Hello wor": 11, 30 nil, again 1); drawing it does not count as taking them. Ours draws a glyph
with the mean of its two edges and fades the shadow and outline along. QuestInfo.lua fades a quest's description
in with it; its missing method aborted QuestLog_Update before the rows were filled.

## Drawing (T-0218)

What draws, in what order and how, all checked against the original's answers on the login screen
(`.re-cache/T-0218-dump.lua`: per frame strata, level, toplevel, shown, visible, alpha, parent; per region,
in GetRegions order, layer, shown, alpha, texture, texture coordinates, vertex colour, blend, or text and
text colour). With our `owtool ui load ... --event FRAMES_LOADED '' --event SET_GLUE_SCREEN login --lua` all 933
frames we share with the original agree, and 918 of their region lists agree region for region; the rest are
float printing, the machine (CVars, the realm name, the sound drivers), SimpleHTML (T-0244) and one dialog the
original had shown once.

**Strata and levels** (frame +0xD0, +0xD4). A frame takes its parent's strata and the parent's level plus one
(SetParent 0x004911B0; no parent: MEDIUM, 0). `frameStrata=` / SetFrameStrata (names: the table at
0x00A43F38, BACKGROUND 1 .. TOOLTIP 8; "Frame %s: Unknown frame strata: %s") sets the frame's and every
child's (0x00491020). `frameLevel=` (below 1: "Frame %s: Unknown frame level: %s") / SetFrameLevel (negative:
"%s:SetFrameLevel(): Passed negative frame level: %d") moves the frame and, by the same amount, its children in
the same strata; a rise is at most 128 (0x004910A0). `toplevel=` and `<HitRectInsets>` are used by
input (below); `clampedToScreen=` is kept for moving frames.

**Regions.** `<Layer level=>` (default ARTWORK; BACKGROUND, BORDER, ARTWORK, OVERLAY, HIGHLIGHT) gives a
region its layer (region +0xCC, 0x00487ED0). A texture (0x00485F40) has texture coordinates (`<TexCoords>`
left/right/top/bottom or a `<Rect>` of the corners; SetTexCoord with 4 or 8 numbers; GetTexCoord answers the
8), a vertex colour, a blend mode (`alphaMode=`, SetBlendMode: DISABLE, BLEND, ALPHAKEY, ADD, MOD) and
horizTile/vertTile. Details the original showed:
- a texture's alpha and its vertex colour's alpha are one byte: `alpha=`, `<Color a=>`, SetAlpha and
  SetVertexColor all set it, GetAlpha and GetVertexColor both answer it;
- colours are kept in bytes, rounded in double (0.78 reads 0.7804; 0.9 is 229, 0.898);
- `<Color>` on a texture without a file makes a texture of one colour (GetTexture: "SolidTexture"); with a
  file it tints it;
- GetTexture drops the file's extension;
- a FontString's SetVertexColor sets its text colour (GetTextColor answers it);
- an edit box makes five regions before its XML: its FontString (its `<FontString>` element sets it up),
  three hidden ARTWORK textures for the selected text and a hidden OVERLAY one for the cursor;
- a button shows NormalTexture, PushedTexture or DisabledTexture by its state (a state without one shows the
  normal one), its HighlightTexture is in the HIGHLIGHT layer; a check button shows CheckedTexture when it is
  checked and enabled, DisabledCheckedTexture when checked and disabled (both OVERLAY). SetChecked reads a
  number: `0` and `"0"` uncheck. A disabled button's text takes its `<DisabledFont>`;
- a button with `text=` and no `<ButtonText>` makes its FontString after its textures;
- ModelFFX answers GetObjectType "Model".

**Regions from Lua** (T-0480). `Script_CreateTexture` (0x004A2010) and `Script_CreateFontString` (0x004A2240)
read the same optional arguments, `[name[, layer[, inherits]]]`:
- arg 2 is a string (numbers coerce through 0x0084E0E0); a non-empty name goes through 0x0048B6C0, with
  `$parent` resolved as for XML.
- arg 3 goes through `lua_isstring` (numbers coerce) and then `FrameXML_ParseDrawLayer` (0x00814F60,
  case-insensitive over BACKGROUND/BORDER/ARTWORK/OVERLAY/HIGHLIGHT). The local starts at 2 (ARTWORK),
  and an unknown name leaves it: no error for a bad layer.
- arg 4 counts only when `lua_type(4) == 4` (LUA_TSTRING strictly; `lua_isstring`'s numbers, tables and nil
  are ignored). A FontString first asks FUN_00496F70(0) for a **Font object** of that name (case-insensitive
  hash lookup, 0x0055F4D0) and applies it with SetFontObject (0x00485160). Otherwise both types call
  `FrameXML_AcquireTemplate` (0x00812CE0) for a virtual Texture/FontString: an unknown name raises
  `%s:CreateTexture(): Couldn't find inherited node "%s"` (or `CreateFontString`), and one already in use
  raises `%s:CreateTexture(): Recursively inherited node "%s"`. `%s` is the frame's name from its self object's
  vfunc +4 (the wrapper at 0x004A81B0, misnamed `Client_GetTimeManager` in the symbol DB), `<unnamed>` when empty.

The object is constructed with RTTI 0x0095D110, initialised with the layer (0x00484470 / 0x00485240), and bound
at 0x00819880. With a template, the template node is applied through its LoadXML (vfunc +4), released with
0x00812D20 and the region's PostLoadXML runs (0x004830E0 for a Texture, 0x004836D0 for a FontString). Without
one, PostLoadXML is **not** called, so a plain `CreateTexture()` has 0 points; with it, SetAllPoints sets
TOPLEFT and BOTTOMRIGHT (0x0048A3E0) and an unanchored FontString gets one point from its `justifyH`.
`CSimpleFont_LoadXML` (0x00497070) also takes a font object from an inherited virtual FontString's own
`inherits`, so `GetFontObject()` names that font, not the template.

**The order** (`ow::ui::DrawList`, frame_draw.hpp): visible frames by strata, then level, then the order they
were made; in each, the layers bottom up, a layer's textures before its font strings (a button's text is its
first region, yet shows over its textures), then region order. The HIGHLIGHT layer draws only for the frame
under the mouse or one with LockHighlight.

**Text** (`ow::ui::GlueRenderer`) is laid out by `FontMeasure::layout`, the same rules as the measurement
(above): the glyphs are drawn from the outline's start, without the shadow offset the pen positions count;
the shadow goes underneath at its offset, an outline is the glyph in black one pixel around (two for THICK).
The vertical pen is not a face ascender: `CSimpleFontString_Layout` 0x006C7B10 passes the font string's y
through for `justifyV="MIDDLE"` and `FUN_006C6CD0` 0x006C6CD0 places a glyph at pen + `HeightToPixels` +
2 (shadow, font +0x180 bit 1) or +4 (outline, bit 8), matching `CGxFont_SetPixelSize` 0x006C22F0's +0x178.
Our atlas bakes the outline's top padding in, so outlined login fonts keep the measured 0.85*px fit (14 at
16, 16 at 19), while a plain CharacterFrame font uses the full height less one shadow pixel (T-0501).
MIDDLE snaps the block top to the nearest pixel: `CharacterNameText`'s 18.75 px box holds a 17 px line and
the original puts it on r.y, not r.y-1. Against the original's CharacterFrame capture the title, level,
stat and tab rows land on the same pixels.
The outline is rasterised into the glyph atlas as a font of its own (`GlyphAtlas::FontOptions::outline`): each
texel is the glyph's coverage at every offset up to the outline's width but its own, composited, which is what
eight black draws of the glyph left, so a glyph costs three quads (shadow, outline, glyph), not ten (T-0246; the
login capture is unchanged within 2/255). With the video options open the glue screen is ~1860 of Draw2d's 4096
quads a frame (`owtool ui load ... --lua show.lua --draw-list`), the audio options ~2110.

**Drawing it**: `openwow --glue` loads GlueXML through `ow::ui::Interface` (also owtool's `ui load`), fires
FRAMES_LOADED then SET_GLUE_SCREEN login, rasterises the fonts the font strings ask for (unhinted, each font's
full character map)
and draws the DrawList every frame with Draw2d: textures through IconCache, tiled ones through a repeating
sampler, ADD through an additive pipeline. A font string is laid out again only when its text, font or wrap
width changes (GlueRenderer keeps the layout per region), so a steady frame allocates nothing (T-0247). The Model frames'
scenes draw under it ("Model frames" below). **The `|cAARRGGBB` colour reaches each glyph** (T-0502,
`Text_Utf8EscapeScanner` 0x006BD5A0 and `CSimpleFontString_Layout` 0x006C7B10): `splitText` keeps the
RRGGBB on each piece, `|r` restores the font's colour, and the renderer tints the laid-out glyph with
it. The client reads the code's alpha byte but forces it to FF, so ours uses the FontString's own
alpha instead; an incomplete code leaves the `|` a glyph, as in the client. **Only the glyph takes it**
(T-0649): the vertex writer `0x006C4440` (from `0x006C5E90`, which passes the CGxString's colour +0x2C,
shadow offset +0x34 and shadow colour +0x30) writes the shadow's vertices first, every one with the shadow
colour (the per-glyph colour array at +0x20 only scales its alpha when the gradient flag, +0x5C bit 5, is
set; `0x006C63E0` doubles the vertex count for it), then the glyph vertices with the per-glyph colours.
The outline is written into the glyph texture (`0x006C9420`) and the original draws it black under the link. Ours drew both
in the |c colour, which put a green halo round GlueDialog's support link. Not yet: SimpleHTML (T-0244),
MOD/ALPHAKEY/DISABLE blending (drawn as BLEND).
The capture compared (T-0218):

```sh
openwow --client "$OPENWOW_CLIENT_DIR" --glue --size 1920x1200 --frames 90 --screenshot ours.ppm
tools/run-original.sh --hook &          # at its login screen, 1920x1200:
tools/orig-capture.sh orig.png
```

## Backdrops (T-0218)

`<Backdrop bgFile= edgeFile= tile= alphaMode=>` with `<TileSize>`, `<EdgeSize>` (default 0.1 of the normalised
height, 76.8 UI units), `<BackgroundInsets>`, `<Color>` and `<BorderColor>` (0x004A2780), or SetBackdrop(table),
makes nine textures in the frame (0x004A2E00), in this order:
- the background, BACKGROUND layer, anchored TOPLEFT (left, -top), TOPRIGHT (-right, -top), BOTTOMLEFT (left,
  bottom) and BOTTOMRIGHT (-right, **top**: the client uses the top inset there);
- the edges left, right, top, bottom, then the corners top left, top right, bottom left, bottom right, all in
  BORDER, each edge size wide (or high), the edges anchored one edge size in from the corners.

The edge file holds eight pieces side by side in that order. Each is cut 1/128 in from its sides and 1/16 in
from top and bottom, whatever the file's size (a 64x8, a 128x16 and a 256x32 file alike). The corners are cut
once. The background and the edges are recut when a shown frame is sized (a never shown frame answers 0..1):
a tiled background runs 0..width/tileSize, 0..height/tileSize; the left and right edges run 1/16 ..
(height - 2 edge)/edge - 1/16 down; the top and bottom edges are turned on their side, the same along the
width. SetBackdropColor and SetBackdropBorderColor set the pieces' vertex colours (and so their alpha).

## Model frames (T-0242)

A Model frame (Model, ModelFFX, PlayerModel, ...; the client's CSimpleModel) shows an M2 scene in its
rectangle. The login screen's background is one: `AccountLogin` (ModelFFX, `setAllPoints`, `fogNear="0"
fogFar="1200" glow="0.08"`, `<FogColor r="0.25" g="0.06" b="0.015"/>`). **SetCurrentScreen loads no model**
(0x004DC000 -> 0x004D82C0 only enters or leaves the character screens' state): `AccountLogin_OnLoad` does
`SetCamera(0)`, `SetSequence(0)`, then `SetModel("Interface\Glues\Models\UI_MainMenu_Northrend\UI_MainMenu_Northrend.m2")`
(`UI_MainMenu` for a streaming trial).

- XML (CSimpleModel_LoadXML 0x0095F800, after the frame's): `file=` ("Frame %s: Bad model file: %s"), `scale=`
  (> 0, else "Invalid model scale"), `fogNear=`/`fogFar=` (at least 0), `<FogColor>` (turns the fog on);
  ModelFFX adds `glow=`.
- Lua (table 0x00B2CB10): SetModel ("Invalid model file: %s" when it does not load), GetModel (the path; with
  none it pushes nothing yet returns one value), SetCamera(index) (rounded; asked before the model loads it
  waits for it, 0x00960190; an index past the model's cameras leaves none, 0x0095F9F0), SetSequence (0..505,
  "Error: %s:SetSequence(sequence) exceeds valid range of 0 - 506"), SetFogColor (turns the fog on), ClearFog
  (off, colour kept), SetFogNear/Far (any number from Lua), SetGlow, SetModelScale ("Usage: %s:SetScale(scale)").
- **GetWidth/GetHeight**: CSimpleModel's layout vtable (0x00A9F1B8) overrides +0x28/+0x2C (0x0095FAA0/0x0095FAF0):
  the explicit size if there is one, else with a model loaded the x / y extent of its M2 header box (0xA0).
  Script_GetWidth then converts that like any normalised size, `* 0x00AC0CBC * 1024 / 0x00AC0CB4`, which
  DDC_SetAspect (0x0047BF90) makes `768 * sqrt(1 + aspect^2)`, and does not divide by the scale. The login
  background's box is 219.038 x 218.416 yards, times 1449.07 at 16:10 = **317399 x 316498**, the original's
  answers. Ours: `ui::modelExtent` (layout.cpp).
- Drawing (CSimpleModel_Render 0x0095FC30): viewport = the frame's rectangle clamped to the screen, depth
  cleared there, then the camera (CM2Camera_SetupView 0x004BECF0): `Matrix_PerspectiveDiagonal(fov, width /
  height, near, far)` with the M2 camera's diagonal fov, and a look-at from its position to its target with
  its roll; without a camera 0x004BEE60's default view. Then the scene. The login camera: fov 2.0944 (120
  degrees diagonal, 63.6 vertical at 16:10), near 0.222, far 2777.8, eye (11.12, -0.04, 2.44) + a track (still
  but for a shake at 21.9..24.5 s of the 66.7 s loop), target (-10.28, -0.04, 2.44); one ambient-only light
  (0.72, 0.83, 0.93) x 1.3.

### Item icons, sequence time, OnAnimFinished and the camera-less view (T-0648)

FrameXML's bag-push animation: `ItemAnimTemplate` (MainMenuBarBagButtons.xml) is a hidden Model with
`file="Interface\ItemAnimations\ForcedBackpackItem.mdx"`, one BOTTOMRIGHT anchor and no size; each bag button has one.
On `ITEM_PUSH(bag, icon)` for its bag, `ItemAnim_OnEvent` calls `ReplaceIconTexture(icon)`, `SetSequence(0)`,
`SetSequenceTime(0, 0)`, `Show()`; `OnAnimFinished` hides it. The model is one quad (4 vertices, 1 bone, no camera)
with texture type 14, one sequence (id 0, 1000 ms), material flags 0x13 (unlit, unfogged, no depth write), blend 2;
its box is x 0..0.0331, y 0.0136..0.0737, z 0.

- **ReplaceIconTexture("texture")** (0x00961120): `lua_isstring` (a number passes), else `Usage:
  %s:ReplaceIconTexture("texture")`. 0x00960320(14, path): only with a model (+0x2A0) it makes a texture of the path
  (0x004B9760) and gives it to CM2Model_ReplaceTexture (0x00825260), which puts it on every texture of that type
  (and the ribbons and particle emitters that use one; before the model loads, it is queued); without a model
  nothing is kept.
- **SetSequenceTime(sequence, time)** (0x009608B0): both numbers or `Usage: %s:SetSequenceTime(sequence, time)`;
  the sequence rounded, the time truncated, no range check (SetSequence's 0..505 check is its own);
  0x0095F610 -> `CM2Model_SetAnimation(-1, sequence, -1, time, 1.0, 0, 1)` with a model. SetSequence (0x0095F5E0)
  is the same at time 0. Both start the animation over even when the id is the same.
- **Time**: CSimpleModel's OnLayerUpdate (0x00960280, shown frames only) advances the frame's scene by elapsed * 1000
  ms (0x0081C9C0). **OnAnimFinished** (script slot +0x360, 0x0095F420): the frame's CM2Model end callback 0x0095F370
  (set by 0x009600E0) runs it when its fourth argument is 0, which CM2Model_OnSequenceEnd (0x0082E790) always passes,
  at each end of the sequence (it keeps looping). The callback reads the frame from its sixth argument while the
  queue drain (0x008321E0) passes the user data as the seventh and eighth: not resolved.
- **Drawing**: the layer draw (0x00960240) queues CSimpleModel_Render after the ARTWORK layer (2). Without a camera
  (+0x2A4) the view is 0x004BEE60: an orthographic box (0x006BF4C0) the size of the frame's rectangle around its
  centre, depths -500..500, z flipped, and the model moved so its origin is the rectangle's bottom left. The
  rectangle is in normalised units (0x0047C020 divides by g_ddcWidth/g_ddcHeight), one unit being the screen's
  diagonal; so the model's coordinates are screen positions in those units. The viewport is the rectangle clamped
  to the screen while the projection keeps the whole rectangle. The model's alpha is the frame's (0x0095FB40).
- **The model's transform** (0x0095FBA0, vtable +0xF4, run by CSimpleModel_Render before the scene; it also runs
  OnUpdateModel, +0x358): position = SetPosition * the frame's scale (+0x7C), the facing, and scale = SetModelScale *
  the frame's scale * g_ddcHeight (0x0047C080(1.0)) * 5/3 (0x00A0B634). For the bag buttons (scale 0.9) at 16:10 that is
  0.9 * 0.53 * 5/3 = 0.795, about 1800 pixels per model unit at 1920x1200; the original's icon measured 51.5 px for
  the 0.0288-unit quad at scale 1 (t = 267 ms), centred where the bone's pivot lands from the frame's bottom left.
- **Its fade**: the batch's transparency track (alpha 0 -> 1 at 133 ms -> 1 at 267 -> 0 at 1000) follows the model's
  own sequence time. Our M2 renderer kept one batch state per model on the global clock; a playing unit now gets its
  own (M2Renderer::Instance::state).
- **Live check** (2026-12-09, owtest/Owtwo, 1920x1200): both clients pinned with an OnUpdate `SetSequenceTime(0, T)`
  for T = 100, 267, 300, 500, 750, 800 on MainMenuBarBackpackButtonItemAnim with INV_Fabric_Linen_01: the frame's
  rectangle (1130.66, 2, 48.0085 x 87.0701) is the same, and the icon's size, place and fade match at every T. An
  `.additem` push shows it, and OnAnimFinished hides it 1000 ms of frame time later.
- **Layout**: the box size of a model frame without one of its own (above) is also what the layout places it with,
  so ItemAnim's rectangle is 0.0331 x 0.0601 normalised units up and left of its anchor.

Ours: `ui::Frame::ModelScene` keeps `iconTexture`, `timeMs`, `sequenceSerial` and the model's sequence lengths;
`FrameScript::stepModels` advances the shown frames with a model file and runs OnAnimFinished (once per update
however many ends it crosses); `ui::modelExtent` sizes the layout; `app::UiModelScenes::paintFile` draws the model
in the game UI (`world::Camera::ortho`, `World::addModel` with a `ReplacedTexture`, the transform above without
SetPosition, which ours ignores, and without OnUpdateModel), remaking it when the file or the icon changes, its
animation held at `timeMs`.

PlayerModel frames in the world (SetUnit, their camera and light): docs/re/paperdoll.md "The model" (T-0348).

Ours: `ui::Frame::model` holds the scene's state; `app::GlueModelScene` (glue_model.hpp) draws the first shown
Model frame with a model through a map-less `world::World` (`m2CameraView`, `World::setSceneLight` with the
model's lights and the frame's fog), under the 2D layer. Its framing matches the original's capture; the
colours do not yet (the sky too bright, the snow slope at the bottom right overdrawn by the sky): the M2
renderer keeps transparent batches in file order and draws one texture per batch, where the client sorts them
and combines two (T-0298, T-0299).

## SimpleHTML (T-0244)

A SimpleHTML frame (CSimpleHTML) shows a small HTML document as one FontString per block. GlueXML uses it for
the TOS, EULA, termination, scan, contest and survey screens (`file="tos.html"` and so on), the credits
(`CreditsText:SetText(GetCreditsText(...))`), the server alert and the HTML dialogs (GlueDialogHTML).

- XML (0x0096DA40, after the frame's): `font=` (one font object for all four styles), `<FontString>` (P and plain
  text), `<FontStringHeader1..3>`, `file=` (read and set as the text), `hyperlinkFormat=` (default `|H%s|h%s|h`,
  constructor 0x0096C820). The hyperlink format is read **after** the file, so a file's links use the default.
- The files are **loose**: `Data/enUS/tos.html`, `eula.html`, `Credits.html`, `Credits_BC.html`, `Credits_LK.html`,
  `connection-help.html` (UTF-8 with a byte order mark, lowercase tags, single-quoted attributes). CreditsFrame
  names `credits.html`; the client runs on Windows, so case does not matter. SFile_OpenFile (0x00424B50 ->
  0x00424780) checks a scanned disk index before the archives for the flags this `file=` read uses
  (docs/re/vfs.md "Loose files shadow archives", T-0413). Ours: `vfs::FileSystem::readLoose`
  (Data/<locale>, then Data, case-insensitive), before the archives.
- SetText (0x0096D890; Lua 0x009750D0 takes anything, nil is no text): the old content goes; the text is parsed as
  XML; root `HTML` with a `BODY` child -> its children: `H1`/`H2`/`H3`/`P` a block in that style, `BR` a block
  holding "\n", `IMG` a texture; anything else is logged "Unknown element type". Not such a document: the whole
  text is one P block, as it is.
- A block (0x0096D170): `align=` LEFT/CENTER/RIGHT (any case, default LEFT) is its justifyH; its text is the
  element's own text with `<BR/>` spliced in as `|n` and `<A href=x>t</A>` as `format(hyperlinkFormat, x, t)` at
  the places they stood (XMLNode +0x30: `XmlNode::textOffset`); every run of white space becomes one space, none
  at the start, after a `|n` or at the end.
- Layout (0x0096CC90): the first block's TOPLEFT on the frame's TOPLEFT, every later one's on the last text
  block's BOTTOMLEFT, lowered by that block's font spacing **rounded up to whole pixels** (0x00493E00; spacing 2
  -> 2.56 and 4 -> 4.48 at 1200 pixels); each as wide as the frame's own width. A style without a font takes P's.
  `IMG` (0x0096C9E0): `width`/`height`/`src`, TOP(LEFT/RIGHT) by `align`; with `align` left/right it floats,
  otherwise the next block goes below it.
- Checked against the original (1920x1200, the login screen): all 1510 SimpleHTML regions agree in type, layer,
  shown, alpha, text and colour, and every block of TOSText (99), EULAText (82) and CreditsText (1267) in its
  offset, width, height and justification, except four that wrapped one line differently; the glyph-level wrap
  above now reproduces all nine punctuation variants of EULAText block 36 (T-0303). The credits are a chain of
  1267 anchors, which our layout's recursion bound (64) cut at 61; it is 4096 now.
- GetBoundsRect (0x0049E700) asks a virtual not followed; ours is the union of the frame's, its shown regions'
  and shown children's rectangles (GlueDialog sizes itself to an HTML text with it).
- Not yet: OnHyperlinkClick/Enter/Leave (hit-testing `|H` links), SetHyperlinksEnabled, the per-style font
  methods (SetFont("h1", ...)).

## Input (T-0243)

`ow::ui::InputRouter` (input.hpp) takes the host's mouse and keys in UI units and the client's key names; `openwow
--glue` feeds it from SDL (glue_screen.cpp), `--glue-type 'owtest{TAB}owtest{ENTER}'` types into it for scripted
runs. What it does, and where it comes from:

- **The mouse's frame**: the top shown frame that takes the mouse, by strata, level and then the latest made (the
  reverse of the draw order), inside its rectangle less its `<HitRectInsets>` (scaled by its effective scale). When
  it changes: OnLeave(motion) on the old one, OnEnter(motion) on the new; `motion` is false when a frame appeared or
  left under a still mouse (re-checked once a frame). Its HIGHLIGHT layer draws, and a button shows its
  `<HighlightFont>`. Buttons, check buttons, edit boxes and sliders take the mouse from the start; other frames with
  `enableMouse=`/EnableMouse.
- **Presses**: OnMouseDown(button) on the mouse's frame ("LeftButton", "RightButton", "MiddleButton", "Button4",
  "Button5"); a toplevel frame (or one inside one) comes one level above the other shown frames of its strata; an
  edit box takes the focus; an enabled button with the mouse on it clicks if RegisterForClicks has that press and
  goes PUSHED. The pressed frame **holds the mouse** (CSimpleTop+0x7C) until no button is held: a second press
  goes to it wherever the mouse is (mouse down 0x00495470), and every release (OnMouseUp) too; it lets go when
  the release's held-buttons mask (event+0x18) is 0 (mouse up 0x004947A0). A PUSHED button's release clicks when
  the mouse is still on it (point test 0x0048F730) and RegisterForClicks has that release ("LeftButtonUp" by
  default, "AnyUp", "RightButtonDown", ...), then goes NORMAL, so with two buttons down only the first release
  clicks (CSimpleButton down 0x0096FA80, up 0x0096FB60). A click: a check button flips first, so OnClick reads
  the new state; then PreClick, OnClick, PostClick(button, down); the second click of a double click runs
  OnDoubleClick instead when the button has one.
- **Dragging and moving (T-0504)**: RegisterForDrag (0x004A0E20) fills the frame's button mask at +0x118; a press
  whose button is in it arms the drag (+0x11C, press point +0x128/+0x12C, CSimpleFrame 0x0048FC30) and squared
  movement >= 0x00AC1264 = 0.0001 starts it (+0x120, OnDragStart(button), 0x0048F950). A release of a registered
  button runs OnDragStop and returns 1 without OnMouseUp (0x0048FCE0). IsDragging reads +0x120. StartMoving
  (Script_StartMoving 0x004A0A40, only when the frame has the movable flag 0x100) captures that frame and the
  mouse (0x00494060); the top's mouse move (0x004945A0) translates it by the mouse delta in its own scale
  (FUN_00493CE0 -> 0x0048E9C0 -> 0x0048ABD0 case 3) and clamps it to the screen with SetClampRectInsets
  (0x004A0310). StopMovingOrSizing clears the capture only if this frame owns it (0x004A0C20). Clicking
  elsewhere never clears the top's keyboard focus (mouse down 0x00495470). Live-checked in the private hooked
  world client (2026-12-01): `OWFocusEdit:SetFocus()` answered `HasFocus()` true; after moving the pointer until
  `GetMouseFocus():GetName() == "WorldFrame"` and clicking there it still answered true and `OnEditFocusLost`
  did not run. A first combined move+click had reported false with the pointer still elsewhere.
- **Keys**: with an edit box's focus the box takes every key: ENTER, ESCAPE, TAB and SPACE run OnEnterPressed,
  OnEscapePressed, OnTabPressed, OnSpacePressed; BACKSPACE, DELETE, LEFT, RIGHT, HOME, END edit and move by the
  client's unit (below); UP and DOWN step through the history or a multi-line box's visual lines (below).
  Typed text goes in at the cursor within letters= (characters), SetMaxBytes and numeric= (digits),
  then OnTextChanged(true) and OnChar(text). Without one, OnKeyDown(key) goes to the top shown frame with
  `enableKeyboard=` (AccountLogin answers ESCAPE and ENTER), OnKeyUp to the same frame. An edit box that hides
  with the focus loses it (OnEditFocusLost), after its OnHide and its children's (CSimpleEditBox::OnFrameHide
  0x009655F0, vtable 0x00A9FD20 +0x74): GlueXML never clears the login box's focus, so without this the hidden box
  kept CharacterSelect's UP/DOWN/ENTER (T-0361). Its OnFrameShow (0x009655C0, +0x70) takes the focus when the box
  has autoFocus (+0x2A0 & 1) and nothing has it; not done yet (T-0288). Key names are the client's
  (its table at 0x00ACDF30: SPACE, ESCAPE, ENTER, BACKSPACE, DELETE, PRINTSCREEN, ...; letters and digits by
  themselves).
- **Edit boxes** (orig: CSimpleEditBox LoadXML 0x00967290: letters, countInvisibleLetters, blinkSpeed, autoFocus,
  multiLine, numeric, password, ignoreArrows, historyLines, then `<FontString bytes=>`, HighlightColor,
  TextInsets): the text sits in the box less its `<TextInsets>`, from the left; a password shows one `*` a
  character; the cursor is the box's OVERLAY texture, four units wide and the font's height (4 x 16 on the
  login screen, GetWidth/GetHeight on AccountLoginAccountEdit, T-0395/T-0518), after the text before it, blinking
  half a second each way while it has the focus. SetText (Script_SetText 0x00975E80, a string or number, else
  `Usage: %s:SetText("text")`) goes through CSimpleEditBox_SetTextFromHistory 0x00966580, as the history keys do:
  text equal to the box's does nothing at all; otherwise the box empties, the text goes in with the cursor at its end
  and OnTextChanged(false) runs (T-0623: HelpFrame's UPDATE_TICKET handler sets "" on a hidden empty box, and the
  OnTextChanged it ran without this hit `cursorOffset` nil in UIPanelTemplates.lua:365). SetFocus 0x00965120 and
  ClearFocus 0x009651F0 also set the caret flag below, so a box gaining or losing the focus runs OnCursorChanged.
  Moving the caret sets the layer flag `+0x2A4 & 4` (`FUN_00963350`, reached by `Script_SetCursorPosition`
  0x009769A0 and by every editing key); when the layer update 0x00967020 sees it, 0x00964A90 places the cursor
  and calls 0x009627E0, which runs `OnCursorChanged(x, y, w, h)` with the caret's prefix width, its negative
  vertical offset by line, and its width and height in UI units (T-0515). Our edit boxes run the handler as soon
  as the caret moves, without a layer-update queue. This is what gives FrameXML's scrolling edit boxes the
  `cursorOffset`/`cursorHeight` their `ScrollingEdit_OnUpdate` reads; without it each script error drew a second
  error from UIPanelTemplates.lua:365. Selection, history, multi-line caret/selection and escape units are in
  (T-0395/T-0392/T-0504); autoFocus on show is not yet (T-0288).

**Edit-box text scrolling (T-0388).** CSimpleEditBox keeps a visible byte range at `+0x2D0` (first byte) and
`+0x2D4` (count), with the caret's byte offset at `+0x2F4`. Its OnUpdate (0x00967670, blinking at `+0x2FC` only
while the caret is inside that range) calls the layer update 0x00967020; dirty bit `+0x2A4 & 1` runs the text
layout 0x00966710. That layout measures the text from the first visible byte with `FUN_00482510` (0x0096689a),
using the FontString's width less 0.8 UI units of right gap (`DDC_GetWidthScale` and `FUN_0047c070`), stores the
count, and cuts the shown FontString to the range. If the caret is outside it, 0x009649D0 moves the start so the
caret sits at `0.25 * width` from the left when it went off the left (constant at 0x009E8CE4) or `0.75 * width`
when it went off the right (0x009E9EE4), clamped to a start of 0, then measures the range again. Moving the caret
within the range does not scroll. Everything outside the range is clipped, including the cursor.

openwow resolves the same rule in a prepass of `GlueRenderer::draw` before the draw list is submitted (the caret
is a texture added before the FontString, so it would otherwise use the previous frame's scroll). The prepass
measures the text before the caret in the frame's effective scale, including a password's `*` characters, and
slides the caret texture with the text; `drawGlyphs` skips glyphs whose ink does not overlap the resolved text
rectangle. It keeps the 0.25/0.75 anchors and the 0.8-unit gap but not the original's byte-range cutting or
multi-line wrapping. T-0518: the client positions edit-box glyphs at the resolved pen, which can be fractional
(822.5 pixels on the login box at 1920x1200). Snapping that pen down to 822 and requiring the whole bitmap inside
the rectangle dropped the first glyph of a short text, so `xšyéz Łł Žž` lost its `x`; the screenshot now starts at
the original's x=825, and the four-unit caret ends at x=937. Verified from scripted screenshots: 40 `a`s in
`AccountLoginAccountEdit` and 80 in `ChatFrame1EditBox` (a scaled frame) both leave the caret at 0.75 of the box
and no changed pixels outside the
box in the text's row band.
- **XML booleans** are the client's (0x00815400): a first letter 1-9, T or Y is true, 0, F or N false, else "on"
  and "enabled" are true. GlueXML writes `password="1"`.
- **OnUpdate(elapsed)** runs once a frame on every visible frame that has one (`FrameScript::update`); the login
  screen's fade to the character screen (GlueFrameFadeUpdate) needs it.
  **The client's order** (T-0401, read from the binary; not compared live): CSimpleTop's update (0x00495320)
  drains the deferred events at top+0xCD8, then walks the 9 strata at top+0xCE4 from the bottom, each level node
  (0x11C bytes, 0x00495BD0) from 0 up to `[strata+8]-1`, and each level's frame list (link frame+0x298, back link
  +0x294) from the head at level+0x14 through 0x00494A10, calling vtable+0x78 (CSimpleFrame 0x00490770: OnUpdate
  at frame+0x144 with `elapsed`, then +0x28/+0x2C on itself and the objects in its list at +0x214).
  Before each call the next node is saved at level+0x18, so a handler that unlinks that node skips it; 0x00493E90
  fixes the saved pointer when the current or next frame is unlinked. A frame (re)joins at the tail (0x006DED60)
  when shown (0x004918F0 -> 0x004960D0 -> 0x00495DE0) or when its strata/level changes (0x00491020/0x004910A0:
  unlink through 0x00493F30 first); hide clears the shown flag before unlinking (0x00491830). A frame linked
  during a walk goes to the side list at level+0xC, spliced on the main tail after it (0x00494A10).
  openwow keeps T-0399's optimisation and visits only frames with a handler, in the same strata/level/join order:
  FrameRegistry assigns a link serial on each (re)link and snapshots one level's handler list before walking it.

**The login** (`DefaultServerLogin`, Script_DefaultServerLogin 0x004DC260: two strings or `Usage:
DefaultServerLogin("accountName", "password")`). The client's login start (0x004D8A30) does nothing while a login
is in flight; an empty name or password opens the OKAY status dialog with LOGIN_ENTER_NAME or LOGIN_ENTER_PASSWORD;
otherwise it copies the name (`||` becomes `|`), opens the CANCEL status dialog (`OPEN_STATUS_DIALOG`, glue event
3) and starts the logon, wiping the password. openwow's host (GlueScreen) then says LOGIN_STATE_CONNECTING, logs on
(`client::Logon`) on a background thread, says CHAR_LIST_RETRIEVING while it connects to the realm (`--realm`, else
the first), and on success fires CLOSE_STATUS_DIALOG and SET_GLUE_SCREEN charselect. CancelLogin and
StatusDialogClick (0x004DC500) drop the step in flight.

**A failed logon** (T-0288) shows the client's LOGIN_* text. The grunt login's result handler (0x008CB160) turns the
server's result into an error code, an index into the GlueString name table at 0x00AB9548 (41 entries, `LOGIN_OK`
.. `LOGIN_ACCOUNT_LOCKED`; past it 0x00465480 formats `LOGIN_UNKNOWN_%d`): 3 BANNED, 4 and 5 UNKNOWN_ACCOUNT (the
client never says which was wrong; with its PIN flag at +0x440 _PIN or _CALL), 6 ALREADYONLINE, 7 NOTIME, 8 DBBUSY,
9 BADVERSION, 0x0A a patch download (state 6, no error), 0x0C SUSPENDED, 0x0F PARENTALCONTROL, 0x10
LOCKED_ENFORCED, 0x11 TRIAL_EXPIRED, 0x12 ACCOUNT_CONVERTED, 0x16 CHARGEBACK, 0x17 IGR_WITHOUT_BNET, 0x18
GAME_ACCOUNT_LOCKED, 0x19 UNLOCKABLE_LOCK, 0x20 CONVERSION_REQUIRED, 0xFF DISCONNECTED, anything else FAILED (0x0B).
The status callback (0x004DA4B0) stores the state and code; Glue_ShowLoginStatus (0x004D80C0) shows state 5's code:
OKAY with the text, CONNECTION_HELP for FAILED, the `_HTML` variants when the text contains `<HTML>` (SStrStrI
0x0076F7E0, any case: the 3.3.5a strings use `<html>`), PARENTAL_CONTROL for 0x13. Observed in the original
(T-0288, realmList pointed at a closed port, then a wrong password): a refused connection shows
CONNECTION_HELP_HTML (FAILED), a wrong password OKAY_HTML. 0x008C53B0 is the Battle.net side's own result switch
(0x67.. codes), not grunt's. openwow: `client::loginErrorCode`/`loginErrorName`, `GlueScreen::loginErrorDialog`; a
logon without a result (no connection, a malformed reply) is FAILED, as observed; the patch download is FAILED too.

**Edit box focus on show and hide**: CSimpleEditBox_OnFrameShow (0x009655C0) gives an autoFocus box (the XML
default) the focus when nothing has it, after OnShow and the children; OnFrameHide (0x009655F0) clears the focus of
the box that hides with it.

```sh
openwow --client "$OPENWOW_CLIENT_DIR" --glue --glue-type 'owtest{TAB}owtest{ENTER}' --size 1280x800 --frames 120 --screenshot out.ppm
# glue: logged in as OWTEST; 1 realm(s), connecting to 'Paradise'
# glue: at the character screen
# glue: 8 character(s)
```

### The character screen (T-0287)

The client keeps the realm's characters in a list of 0x198-byte entries (0x00B6B240, count 0x00B6B23C): the
name at +8, the zone (an AreaTable id) at +0x3C, the flags at +0x170, the customize flags at +0x174, race,
class and sex at +0x178..+0x17A, the level at +0x180; the selection is a 0-based index (0x00AC436C). openwow
keeps the same in `FrameScript::environment.glue` (`src/ui/src/glue_characters.cpp`), filled by the host
(`GlueScreen`) from SMSG_CHAR_ENUM. The glue events the screen gets are numbered by the table at 0x004DBC70:
3 OPEN_STATUS_DIALOG, 7 CHARACTER_LIST_UPDATE, 8 UPDATE_SELECTED_CHARACTER, 0x17 FORCE_RENAME_CHARACTER.

- **The list arrives** (0x004E4610): the selection is the `lastCharacterIndex` CVar, 0 when that is not a listed
  index (and for an empty list); UPDATE_SELECTED_CHARACTER with the 1-based index, then CHARACTER_LIST_UPDATE.
  `GetCharacterListUpdate` (0x004E4530) empties the list and asks again: the CANCEL status dialog with
  CHAR_LIST_RETRIEVING (0x004D95C0) and CMSG_CHAR_ENUM. CharacterSelect_OnShow calls it whenever
  `IsConnectedToServer()` (0x004DDA50: 1 or nil), so openwow's login only connects to the realm and lets the
  screen ask.
- **`GetCharacterInfo(index)`** (0x004E3170) answers ten values: name, race and class for the character's sex
  (0x00715970 / 0x007159E0: that sex's name, else the other's, else the plain one), level, the zone's name or
  nil, the sex (2 male, 3 female: the table at 0x009F3CD0), then real booleans (0x0084E4D0): ghost
  (flags & 0x2000) and paid customize, race change and faction change (customize & 0x1, 0x100000, 0x10000). An
  index not listed answers nil, nil, nil, 0, 0 and five nils.
- **`SelectCharacter(index)`** (0x004E4580): an index not listed selects the first; the client builds the
  character's model (0x004E3CD0, below) and fires UPDATE_SELECTED_CHARACTER.
- **`GetSelectBackgroundModel(index)`** (0x004E3620) names the scene behind the character: a death knight's is
  the class's own (ChrClasses 6's file name, DEATHKNIGHT), a gnome's the dwarves', a troll's the orcs', any
  other race its ChrRaces file name; an index not listed is the orcs'. (The client answers "CharacterSelect"
  while both flags at 0x00B38180 are set, 0x00428010; nothing in openwow sets them.) GlueParent's
  `SetBackgroundModel` turns it into `Interface\Glues\Models\UI_<name>\UI_<name>.m2` and calls
  `SetCharSelectBackground` (0x004E44E0 -> 0x004E3C10), which sets the model of the frame
  `SetCharSelectModelFrame` (0x004E2F60) named unless the path is empty or already shown (no case). Then
  `SetLighting` calls the ModelFFX's light methods (table 0x00AC465C: ResetLights, AddLight,
  AddCharacterLight, AddPetLight; below).
- **`EnterWorld()`** (0x004DC510 -> 0x004D9BD0): connected and with a character selected; a character with
  flags & 0x4 opens the OKAY dialog with CHAR_LOGIN_LOCKED_FOR_TRANSFER, & 0x1000000 CHAR_LOGIN_LOCKED_BY_BILLING
  (response codes 0x54, 0x55, named by 0x006B0F40), & 0x4000 fires FORCE_RENAME_CHARACTER
  CHAR_RENAME_DESCRIPTION; a race or class needing a later expansion than the account's (ChrRaces +0x50,
  ChrClasses +0x2C against the login's +0x2F2D) says CHAR_LOGIN_DISABLED (0x52). Otherwise `lastCharacterIndex`
  becomes the selection and the client logs the character in (0x006B1020). Not modelled: the declension check
  (FORCE_DECLINE_CHARACTER, Russian clients only) and the game tips. openwow's host then sends
  CMSG_PLAYER_LOGIN on a background thread (`Session::enterWorld(CharacterInfo)`, no new list), and once the
  world is verified the session goes to the world as the interim front end's does.
- **`DisconnectFromServer()`** (0x004DDA10) closes the realm connection (the Back button; the script then shows
  the login). `Get`/`SetCharacterSelectFacing` (0x004E3000, 0x004E3030) are in degrees around a facing in
  radians (0x00B6B204), kept only while there is a character model (openwow: while a character is listed).
  `RequestRealmSplitInfo` sends nothing yet.
- **The character's model** (0x004E3CD0, from SelectCharacter and the list's arrival; T-0403): the facing goes
  to 0, the selection's model is built once per character (+0x188) and hung on the **background model's
  attachment 0** (CM2Model_AttachToParent 0x00831630 on the model frame's CM2Model, frame+0x2A0; the pet, +0x18C,
  on attachment 1), with a local transform of no offset, turned about z by the facing, scale 1 (0x004E2E70 ->
  0x008251D0). The attachment's bone animates in UI_Human (rotation and scale keys), not in UI_Orc or
  UI_NightElf. Items (slots 0..22, display id not 0): no helm with flag 0x400, no cloak with 0x800; a hunter
  (class 3) shows the ranged weapon (hand point 2, CCharacterComponent_WeaponAttachment slot 17 unsheathed) and
  no main or off hand, anyone else no ranged weapon. openwow (app::GlueModelScene, app::characterSelectEquipment)
  places the model each frame from the background's bones and the frame's scale; compared with the original
  (Owtwo in UI_Human, facing 0 and 90; Owhunt in UI_Orc): same place, size, facing and weapons.
- **Pet, quiver, ghost** (T-0405). The bag slots 19..22 go to character component 11 when their display has a
  model (0x004F2640), the last one winning: `Item\ObjectComponents\Quiver\` + model 0 on attachment 26 with
  texture 0 (0x004EF250, 0x004EF3B0) - Owhunt's quiver, as the original. The pet (CHAR_ENUM petDisplayId, level,
  family at the character's +0x164..+0x16C): CreatureDisplayInfo -> CreatureModelData, scale = model scale x
  display scale, or with a CreatureFamily row min + (max - min) x (level - minLevel) / (maxLevel - minLevel), the
  level held to the range; hung on attachment 1 with no turn of its own, lit with the pet set (+0xA68) - Owlock's
  imp, as the original (its flames needed T-0405's emitter fix, docs/re/particles.md). Its opacity
  (CreatureDisplayInfo +0x14 into the model's +0x178) is not applied. A ghost (flags 0x2000): spell visual kit
  989 (0x004E2CE0) hangs its effects through 0x004E2C30 (base effect 717 Spells\Ghost_state on attachment 19) and
  sets the model colour from CharProc 1 (0x8CB9FD) and the alpha from CharProc 14 (0.5), drawn as one layer by
  the zfill depth prepass (docs/re/m2-scene.md, T-0468: ours showed the far arm and back through the body); every model's lighting
  callback takes its ghost set, or without one a light straight down with LightParams 3's direct and ambient at
  midnight (0x0065C290(3) on 0x00AF4A1C; band id x 18 - 17 + 0/1 via 0x007EBF30): direct (94,153,198), ambient
  (26,56,85). Not modelled: the ghost's screen effect - 0x004E3CD0 switches the glow effect to 0x00B6A184 with
  0.15 instead of 0.4 (0x00AC4420/0x00AC441C into 0x007ECEF0()+0x12C), which bleaches the whole frame, sky
  included (T-0406); without it our ghost reads darker than the original's (compared with Owlooter released).
  **No fog for a ghost** (T-0408): the ghost's default light starts from a zeroed light set (CGxLightSet_Init
  0x00834900, fog included) and 0x004E3A20 returns before its fog block, so the background (and the character) of a
  ghost has none; ours did, which made the background hazy. The fog block runs only for a set with byte +0x1B5,
  which SetCharSelectBackground (0x004E3C10) and SetCharCustomizeBackground set on the background's live set; byte
  +0x1BC (set only by the customize screen, 0x004E0040, and its character 0x004E13A0) keeps a set out of the ghost
  branch. Compared with the original (Owlooter, ffxDeath 0 and 1, region means): within about 10/255, sky aside
  (T-0299). The ghost's translucent body is still covered by the background's blended batches (ground layer,
  clouds) drawn after it: blended batches are not sorted back to front (T-0298).
  The glow effect object (0x008C02E0) itself is not modelled either.
- **The light sets** (T-0390). A ModelFFX keeps six (frame +0x368 + n x 0x1C0: background, character, pet, each
  live then ghost): a count, four CGxLights of 0x6C bytes and an "added" byte (+0x1B4). ResetLights (0x004E6BE0)
  clears counts and flags; AddLight/AddCharacterLight/AddPetLight (0x004E6C60/0x004E6D60/0x004E6E60) pick the
  ghost set when argument 1 is a number rounding to non-zero, parse the rest (0x00960A10) and append while fewer
  than four, setting "added" (a fifth is dropped). The parse: enabled (truncated; a disabled light is still
  appended); then omni, the direction and the ambient intensity must be numbers (else the usage error naming the
  frame); a colour is read only when its intensity is not 0 and three numbers follow, clamped to 0..1 and kept as
  bytes, trunc(x*255+0.5) (0x0061BE50 -> 0x0048BD20; peeked: RaceLights' 0.52196 is 133), else white and nothing
  is consumed; the diffuse intensity and colour may follow. Each model the scene draws has a lighting callback
  (0x004E3A20, model +0x2AC, its set at +0x2B0: the background's, the character's +0x6E8, the pet's +0xA68): a set
  with "added" is cleared and lit with its lights only, merged into one directional light (docs/re/lighting.md
  "Merged lights"); without, the model keeps the scene's. Peeked in the original at the Human screen: the
  character set holds RaceLights.HUMAN's three lights with their directions and byte colours times intensity.
  openwow: ui::Frame::ModelScene::lights, app::GlueModelScene lights the background with its set (replacing the
  model's own lights) and the character, with what it holds, with its own (World::setUnitLight). Compared with
  the original (Owtwo/Human, Owhunt/Orc): same lighting to the eye, region means within about 10/255. Not
  model's own point lights are separate from the merged directional set and stay live even when the frame's set
  replaces it (T-0470, docs/re/lighting.md "Glue model point lights"); `UI_NightElf.m2` has three, which had made
  that screen far too dark. Not modelled: the ghost sets (T-0405), the pet's set.

The glue's Interface registers the client's CVars and reads ChrRaces and ChrClasses (with their expansions),
as the game's does. `GetServerName` answers the realm connected to (the host sets `realmName`).

Observed 2026-11-12 with real input (TESTING.md "Real mouse and keyboard input"): the account's eight
characters listed with level, class and zone under "Paradise", a click selecting (a death knight's background
is UI_DEATHKNIGHT), and Enter World putting Owcastbar in Northshire with FrameXML up.

## The in-game API (T-0325)

`CGGameUI::Initialize` @ `0x0052A980` builds the game UI: `FrameScript_Initialize` (`0x00819BB0`), the game's
script functions (`0x005120E0`: the table at `0x00AC80B0`, 310 entries, then 63 more registrars, about 2000
names in all; `0x00512280` unregisters them), the event names (`0x0081B5F0(0x00C24EB0, 722)`, written by
`0x00608880`; an event's id is `(slot - 0x00C24EB0) / 4`), the frame types, `FrameXML.toc`, `Bindings.xml`
(`0x00564760`), and then, in this order:

1. the add-ons that load at start (`0x005F84A0`; each through `0x005F80B0`, which fires `ADDON_LOADED` (423)
   with the add-on's name; all of the shipped Blizzard ones are load-on-demand),
2. the `uiScale`/`useUiScale` CVars (`0x005238A0`) and `SavedVariables.lua` for the account and the character
   (`0x00512930`),
3. `0x00518C80` asks for account data types 0 and 1; `0x006B9050` runs the callback at once when the data is
   not pending, else when it arrives, and the callback (`0x00518BF0`) fires `VARIABLES_LOADED` (424) once both
   are in,
4. UIParent's scale (`0x005240E0`, "The UI's scale" below),
5. with the player in the world, `0x00528010`: `PLAYER_LOGIN` (253) once per UI, `PLAYER_ENTERING_WORLD` (255),
   then about 60 subsystem refreshers that fire their own update events (not read yet).

Events go out through `0x0081B530(id, format, ...)` → `0x0081AC90` (`%s %d %f %u %b`); nothing happens for an
event no frame registered. `Interface::enterWorld` does steps 3 to 5 in the synchronous order;
`owtool ui load ... --game --enter-world` runs them after the load.

`ow::ui` registers the functions the load and those three events reach (`game_api.cpp`, the game types' methods
in `game_methods.cpp`). Each answers as its original does when the system behind it is empty: no player object,
no group, no queue, no channels. "player" falls back to the character the glue screens selected, as the client
does before the player object exists (`UnitName` → `0x006B1060`, race `0x006B1070`, class `0x006B1080`, sex
`0x006B1090`, level `0x006B10A0`): `FrameScript::Environment::character`, `owtool --character
NAME,RACE,CLASS,SEX,LEVEL`. Class, race and faction names come from ChrClasses, ChrRaces, FactionTemplate and
FactionGroup (the in-memory rows: a class's name at `+0x10`, female `+0x14`, male `+0x18`, file `+0x1C`; the
sex's name is preferred, then the other, then the plain one, `0x007159E0`), inventory slots from
PaperDollItemFrame.dbc.

**CVars.** The game sees the client's own (`core::registerClientCVars`, 443 `ConsoleVar_Register` sites; the
defaults are extracted by `re/scripts/extract_cvar_defaults.py`, the 30 computed ones are written out by hand in
`client_cvars.cpp`). The lookup ignores case (`0x00767460` → the hash table `0x0055F4D0`; FrameXML asks for
`uiscale`). `GetCVar` answers nil for an unknown CVar and for one registered with `0x40` (`accountName`);
`GetCVarDefault`, `SetCVar` and `GetCVarMin`/`Max` raise `Couldn't find CVar named '%s'`.

**LoadAddOn** (`0x00528920`) checks the add-on (`0x005F7E90`: missing 1, disabled 2, banned 3, corrupt 4,
interface version below 20000 8, insecure 7, a dependency's reason as `DEP_<reason>`; the names at
`0x00AD17B4`) and loads it (`0x005F80B0`: its dependencies, its TOC, its `Bindings.xml`, its saved variables;
the block is headed `Loading add-on <name>` in FrameXML.log). Ours loads any add-on the archives have, once,
and answers `MISSING` for the rest; the checks are not modelled.

**Handlers named in XML.** `function="VehicleExit"` and the like name API functions directly, so every one must
exist when the XML loads or the client logs nothing and we log "Unknown function". The actions FrameXML calls
only on a click (trades, invites, petitions, vehicle controls, quest watches, ...) are registered as
`kNotWired`: they do nothing and log once that they were not wired.

**Fonts in XML.** `font=` on a FontString may name a Font object rather than a file (MoneyInputFrame.xml:
`font="GameFontHighlightLeft"`); the original takes that object's font and logs nothing. A FontString that
inherits a *virtual FontString* (WatchFrame.xml's `WatchFontTemplate`, itself inheriting `GameFontHighlight`)
gets that template's font, through the template's own `inherits`.

**`string.format`** (`Script_format` 0x00853C50) takes positional arguments, `%1$s` to `%99$s`; the argument
counter continues from the last one used, so `"%2$s %s"` takes arguments 2 and 3. `%F` is `%f`.
`third_party/lua51/src/ow_format.c` replaces the stock one.

**Against the oracle** (`.re-cache/ui-oracle/FrameXML.log`, a `ReloadUI` in game): **the FrameXML.toc block is
identical, line for line** (`owtool ui load ... --debug 1 --game`, T-0325); only the add-on block after it
differs, as below. it ends with
`Blizzard_TokenUI`, which MainMenuBar loads when the character has currencies, and has no `Blizzard_CombatLog`
although `PLAYER_LOGIN` loads it (`CombatLog_LoadUI`); why is open. Ours loads the add-ons the events ask for
(Blizzard_CombatLog, Blizzard_CombatText, and Blizzard_DebugTools whenever a Lua error reaches
`_ERRORMESSAGE`).

**World-entry calls (T-0362).** FrameXML asks for `GetNetStats`, `GetRestState`, `IsXPUserDisabled` and
`GetWeaponEnchantInfo` immediately after entering the world. The original's `GetNetStats` (`0x00510AC0`) pushes
three numbers (bandwidth in/out and latency); openwow has no counters, so it answers `0,0,0`, which is enough for
MainMenuBarMicroButtons.xml's per-frame latency check. `GetRestState` (`0x0051B8B0`) reads Exhaustion.dbc by
`PLAYER_BYTES_2` byte 3 and answers id/name/factor (checked with the hook: `1/Rested/2` for Owbot);
`IsXPUserDisabled` (`0x00614140`) reads PLAYER_FLAGS bit 25 and answers a Lua boolean. `GetWeaponEnchantInfo`
is in `docs/re/unit-auras.md`.

**The resting icon (T-0346).** `Script_IsResting` (`0x0060DD40`) finds the active player (type `0x10`), reads the
PLAYER_FLAGS word at the player block's `+0x1008 + 8` and pushes **the number 1** when bit 5 (`0x20`) is set, or
**one nil** when it is clear (push-nil `0x0084E280`, push-number `0x0084E2A0`); it never pushes a boolean, and
always leaves exactly one value. `FrameXML/PlayerFrame.lua`'s `PlayerFrame_UpdateStatus` (lines 432-470) uses it
to show the "zzz" `PlayerRestIcon`/`PlayerRestGlow` before it considers the combat and hate-list states; it calls
that function at `PLAYER_ENTERING_WORLD` and `PLAYER_UPDATE_RESTING`. The client's own flags callback
`Player_OnFlagsChanged` (`0x006E0FD0`) fires event `0x18D` when the XOR with `0x20` changes; the event-name builder
`FrameScript_InitGameEventNames` (`0x00608880`) maps `0x18D` to `"PLAYER_UPDATE_RESTING"` (string at `0x00C254E4`).
We implement the Lua answer and doctest it; **firing that event on a live flag change is a follow-up**, so the icon
updates when FrameXML otherwise refreshes but not yet from the change alone. `GetRestState` (`0x0051B8B0`) and its
Exhaustion.dbc lookup were already in from T-0362. No two-client capture was made for this slice: the rule is static
decompile + doctest only.

`debuglocals` (`0x00819A60`) returns no value in the release client (its debug flag `0x00D3F79C` is off), but
Blizzard_DebugTools.lua:432 formats its answer with `%s`; openwow therefore answers an empty string so a Lua
error no longer makes the error handler fail. `<Animations>` creates real named objects, too: the original's
`TutorialFrameCallOutPulser` is TutorialFrame.xml's `$parentPulser` Alpha, whose `GetObjectType()` is `"Alpha"`
(checked under the hook). T-0337 binds those XML names as globals with real `Animation`/`AnimationGroup`
script objects: `<Animations>` loads their fields (`duration`, `change`, `startDelay`, `order`, `looping`,
`x`/`y`) and `<Scripts>`, `CreateAnimationGroup`/`CreateAnimation`/`GetAnimations`/`GetAnimationGroups` work,
and `FrameScript::update` steps the groups. The handlers are compiled with the client's templates: group
`OnStop`/`OnFinished(self, requested)`, `OnUpdate(self, elapsed)` and `OnLoop(self, loopState)`
(0x00497800); an Animation's `OnStop(self, requested)` and `OnUpdate(self, elapsed)` (0x00497500). Alpha
and Scale write the parent's alpha/scale from the value captured at Play (0x004A6EA0); NONE/REPEAT/BOUNCE
come from the group's `looping` field (0x008152A0). Playback is driven by our frame update, not observed in
a live rendered client: Translation/Rotation change no layout yet.

### Animation orders (T-0534)

The group's update (`CScriptRegionScript::OnUpdate` 0x0049C350, reached from 0x0049C760) does **not** tick
every child. `+0x90` is the index of the current order bucket (the buckets are the array at `+0x48`, one
list of children per order), `+0x8d` is the direction (1 forward, 2 backwards), `+0x8c` the loop kind and
`+0x44` the bucket count. Each update:

1. In the forward direction it forces every child in the buckets *before* the current one to progress 1.0
   (vtable +0x2c) and sets the current bucket's children to their stored final progress (the value at child
   +0x90, computed by `CSimpleAnimScript_SetProgress` 0x004985F0); in BOUNCE it walks the earlier buckets
   the other way. The group's own OnUpdate handler fires around this.
2. `CSimpleAnimScript_Tick` 0x00498D50 advances each child of the **current** bucket only: 0x004985F0 adds
   elapsed to child `+0x84`, clamps progress `+0x88` over `startDelay + duration + repeat` (`+0x6c/+0x70/+0x74`)
   and returns how much of the frame time that child consumed; 0x00497AC0 fires the child's OnUpdate. When
   progress reaches 1 the child's OnFinished (+0x5c) fires once. The group takes the largest consumed time
   among its children (`local_10`) and re-runs the loop with `elapsed -= local_10`.
3. `CScriptRegionScript_AdvanceOrder` 0x0049B470 increments `+0x90` (or decrements it in BOUNCE) only when
   all children of that bucket are done, then restarts with the time left over. At `+0x90 == +0x44` it either
   resets the state and fires the group's OnFinished (vtable +0x34), or, when `+0x8c` is looping, sets flag 8
   for OnLoop and restarts: **all** children are reset, but only the new current bucket is started
   (0x0049A8F0 -> 0x0049AD80; OnPlay at child +0x44). Group Play itself is 0x004A6EA0 -> 0x0049A8F0: it
   resets with `+0x90 = -1`, direction 1, then starts bucket 0. A directly played animation uses 0x004A4F40
   -> 0x0049AD80. Stop/Finish run through the same +0x88 pending-finish flag (0x10).

So a later order cannot begin before every earlier one has finished, and its start delay starts when its
bucket begins, not at group Play.

**Timing comparison (2026-11-27, T-0534).** Two Alphas in one group (`-1` over 0.2 s at order 1, `+1` over
0.2 s at order 2) were sampled through `GetAlpha()` in each client at ~0.033 s per frame. The original ran
from its own hook overlay (`OW_RUN_DIR=/tmp/opencode/t0534/orig-run`, `tools/orig-lua.sh -q -f
/tmp/opencode/t0534/sample-glue.lua`, results from `ow-result.txt`), ours from
`/tmp/opencode/t0534/ours-sample.lua` with `OPENWOW_CLIENT_DIR=/mnt/big_media/Downloads/WarmaneLocal` and
`build/debug/src/app/openwow --size 800x600 --frame-ms 33 --novsync --script ...`. `sleep(1)` must come
before the first `ui()` call: the glue UI VM is created on frame 1, while script calls are delivered on
frame 0. Original (frames 1-14): `1.0000 0.8353 0.6706 0.5059 0.3412 0.1765 0.0118 | 0.1529 0.3176
0.4824 0.6471 0.8118 0.9843 1.0000`; ours: `1.0000 0.8350 0.6700 0.5050 0.3400 0.1750 0.0100 |
0.1550 0.3200 0.4850 0.6500 0.8150 0.9800 1.0000`. `A_DONE`, `B_PLAY` and `B_DONE` land on the same
frames; the ≤0.005 alpha difference is the original's 0.032-0.034 s elapsed jitter against our exact
synthetic 0.033 s. This is a numeric comparison, not a visual screenshot comparison.

FrameXML uses this for glow/flash sequences: `AlertFrames.xml:56-59`
sets an Alpha of change -1, duration 0 at order 1 then +1 over 0.2 s at order 2; `:151-155` fades a shine
in over 0.2 s, moves it and fades it out at order 2 (with a 0.35 s start delay on the second Alpha), and
`:176-179` has an Alpha +1 for 0.2 s followed by -1 for 0.5 s. openwow now keeps `currentOrder` on the
group, starts only that bucket's animations, carries the leftover time to the next bucket and restarts the
whole group on a loop. The animation's kind is parsed once when it is created (the client's distinct
anim-script classes), and all progress/end checks use one nonzero-duration helper.

## The UI's scale (T-0326)

The game UI is not drawn at scale 1: `CGGameUI_UpdateUiScale` (`0x005240E0`, at Initialize and whenever the
window is resized, CSimpleTop + 0x1240) gives **UIParent** a scale (`0x00513240`: SetScale, never below 0.64,
then `UPDATE_FLOATING_CHAT_WINDOWS`, event 0x211):

- `useUiScale` on and `uiScale` (narrowed, below) at least 0.64: that.
- otherwise (`0x0051FB80(width, height)` in pixels, then `DISPLAY_SIZE_CHANGED`, 0x1C1): 1 up to 768 pixels
  high, else 768 / height; narrowed; **at least 0.9** (`0x00A02A34`) and 0.64.
- *narrowed*: on a window narrower than 4:3 (`aspect * 3 < 4`) at most `aspect * 3/4`. The aspect
  (`0x0050F7C0`) is `gxResolution`'s width over height with `widescreen` on, else 4:3.

So with the defaults (useUiScale 0) every window over 853 pixels high gets 0.9. Measured in the original at
1920x1200: `UIParent:GetScale()` 0.9, `UIParent:GetWidth()` 1365.33, and `GetScreenWidth()`/`GetScreenHeight()`
answer 1365.33/853.33 - in game they read UIParent (`0x0051AEF0` reads `0x00BD0778`), at the glue screens they
answer 1228.8/768. `ow::ui::gameUiScale` is the rule, `Interface::enterWorld` applies it (the window's own
aspect stands for gxResolution).

**A resized window** (T-0342) goes to CSimpleTop's handler `0x004955E0`: `0x006BE020` keeps the new pixel size and
rasterises every font again at it, every frame in a list at CSimpleTop+0xCD4 gets vtable+0x88, then the UI's own
callback at CSimpleTop+0x1240 runs with the size: at the glue screens `0x004D8860` (GlueParent SetScale(1) again, no
event), in game `0x005240E0` as above (UIParent's scale, `UPDATE_FLOATING_CHAT_WINDOWS`, and `DISPLAY_SIZE_CHANGED`
unless `uiScale` was used). The screen stays 768 units high and gets as wide as the window's aspect. Ours:
`ow::app::followWindowSize` once a frame (the swapchain's extent) -> `Interface::resize` -> `GlueRenderer::clearFonts`,
`prepareFonts` and a new Draw2d atlas (the old one is retired: frames in flight still sample it). Not modelled: the
aspect kept at `0x00BD07F8`/`0x00B6AF84` and what an aspect change does (`0x0051D960`: the blocked-action events
0x1A9-0x1AC when the code is tainted, else a flag at `0x00BD0791`). Observed (nested Xwayland, xdotool windowsize):
the login screen at 640x700 and 1024x500, and in game at 900x600 the main menu bar at the bottom, centred; at 640x720
(narrower than 4:3) UIParent keeps the 0.9 minimum, so the bar is wider than the window, centred.

### Edit box keys and history (T-0392)

The edit box's key handler is `CSimpleEditBox_OnKeyDown` 0x00967760 (vtable 0x00A9FD20 +0xA4; the key code at event
+0x10: 0x201 Enter, 0x203 Tab, 0x204 Left, 0x205 Up, 0x206 Right, 0x207 Down). Its flags at +0x2A0 (LoadXML
0x00967290 stores them at +0x280 of its own `this`): 1 autoFocus, 2 multiLine, 4 numeric, 8 password, 0x10
ignoreArrows, which SetAltArrowKeyMode sets too (0x00962C30).

- **ignoreArrows**: an arrow pressed without Alt (0x0047D230(4) and (5), left and right Alt) is not handled: the
  handler returns 0 and the key goes on to the bindings. ChatFrameEditBoxTemplate has `ignoreArrows="true"`, so in
  the chat box the plain arrows turn and move the character and Alt-Left/Right move the cursor.
- **Up and Down** in a single-line box bring back history lines; in a multi-line box they move one visual line,
  keeping the column where wrapping allows, and Shift extends the selection (0x00964550, T-0504).
- **The keys** (T-0395; key codes 0x202 Backspace, 0x204-0x207 Left/Up/Right/Down, 0x208 Insert, 0x209 Delete,
  0x20A Home, 0x20B End; Ctrl is `0x00963510`, Shift `0x009634E0`): Left/Right a character (`0x00964000`,
  `0x00963D80`), with Ctrl a word (`0x00964050`, `0x00963E40`: the white space next to the cursor, then the word);
  Home/End the line (`0x00964200`, `0x009642E0`: to a `\n`), with Ctrl the text (`0x009643C0`, `0x00964480`).
  Backspace / Delete a character (`0x00963B10`, `0x009639B0`), with Ctrl a word (`0x00963B60`, `0x00963A10`); each
  of these takes the selection instead when there is one. Shift-Delete cuts, Shift-Insert pastes, Ctrl-Insert
  copies. Ctrl with a letter: A selects all, B/F are Left/Right, C copies, X cuts, V pastes, D deletes forward,
  K and U delete to the end and the start (`0x00963C90`, `0x00963C60`, whatever is selected), W is Ctrl-Backspace,
  N/P the next and previous history line (in a multi-line box too). The moves and deletes step one client unit,
  not one character: `FUN_00962CC0` builds a per-byte table (0x00962D50 is the mover at +0x2B8) from
  `Text_Utf8EscapeScanner` 0x006BD5A0, whose kinds are 0 = UTF-8 glyph, 1 `|cAARRGGBB`, 2 `|r`, 3 line break,
  4 `||`, 5 `|H...|h`, 6 `|h`, 7 `|T...|t`, 8 `|t`. With the key handlers' `param_4 = 1` an opener (`|c`, `|H`,
  `|T`) steps together with the visible character after it, a closer (`|r`, `|h`, `|t`) with the one before it,
  and a whole link is one unit; HighlightText asks for raw bytes (`param_4 = 0`, 0x009636A0). Openwow uses the
  same grouping through `textUnit` (T-0504).
- **The selection** is bytes [+0x2E4, +0x2E8), 0, 0 for none. Shift with a move: an empty selection starts at the
  cursor, then each step moves the end the cursor is at (`0x009631A0`); a move without Shift clears it. Typing or
  pasting replaces it (`0x00965960`), a delete takes it (`0x00963260` -> `0x00962F90`: the cursor where it
  began). HighlightText(start = 0, end = -1) (`0x00976080` -> `0x00963140`): numbers truncated, start clamped to
  the text, an end below 0, past the text or before start is the end.
- **The clipboard**: copy (`0x009632D0`) puts the selected bytes on it (a password box an empty string), first
  filtering them through `FUN_006BDC50` with flags 0x1500 (T-0504). The flag table at 0x00AD99C8 is indexed by
  the scanner's kind: 0x100 for `|c`/`|r`, 0x200 a line break, 0x400 a link, 0x800 `||`, 0x1000 a texture;
  0x1500 therefore drops colour, link and texture markup, folds `|n`/CR/LF/CRLF into one '\n' and a literal
  `||` into '|', and leaves ordinary text alone. Paste (`0x00965ED0` ->
  `0x00965CE0` a character at a time) types a tab as four spaces, drops other control characters (keeps `\n` in a
  multi-line box) and doubles `|`. openwow: `FrameScript::Environment::clipboardText` / `setClipboardText`, SDL's
  clipboard in the app.
- **Drawn**: the box makes three ARTWORK highlight textures and the OVERLAY cursor; the constructor (`0x00966B70`)
  colours the highlights 0xFF606060 (`<HighlightColor>` sets all three) and the cursor white. On one line the first
  highlight is anchored LEFT to the FontString's LEFT at the selection's start, as wide as the selection, the
  font's height. The caret and the selection's edges stand at the **pen position** of the glyph there, not at the
  prefix's measured width (which ends at the last glyph's bitmap): on the 1920x1200 login screen "hello world"
  selected 2..7 is x 15.36 width 27.52, the caret at 7 is 42.88 (the prefix "hello w" measures 43.52), the same in
  openwow (`FontMeasure::caretX`) for six selections. Multi-line boxes (T-0504): wrapped lines come from
  `FontMeasure::layout` (which keeps each glyph's byte offset), Up/Down follow the visual line (0x00964550), and
  a selection spanning lines draws the first highlight from its start, any middle ones across whole lines and the
  last to its end (`HighlightText`/the layer update 0x00965D70); the caret's y follows its line. Live capture
  (2026-12-01, 1920x1200 world, 500x200 box, FRIZQT 24, `HighlightText(6, 42)`, three lines): selected minus
  cleared changes x706..1003 y564..636 in the original, 12963 pixels above a 20/255 difference, in three 24px
  rows: x780..1002 (tail of line 1), x707..1002 (whole line 2), x707..773 (head of line 3). The first live ours
  capture had only the last row: `editPointAt` mapped a byte at a line's `endByte` (the LF) to the next line's left
  edge and the middle highlight ended at the next line's first byte. With those boundaries fixed ours draws all
  three rows (x785..932, x712..921, x712..779, same 24px step); its spans are narrower because this client's font
  host has narrower FRIZQT advances.
- **The history** is a ring of `historyLines=` / SetHistoryLines slots (+0x310 their number, +0x318 the array, eight
  bytes each: the text and its taint) and one cursor (+0x314) that is where AddHistoryLine writes and also the
  line last recalled (AddHistoryLine 0x00964690: slot = text, cursor = cursor + 1 mod size). Up (0x00966670) takes
  the nearest filled slot before the cursor and Down (0x00966600) the nearest after, going round, and the cursor
  moves there; so a line added after recalling one replaces the recalled one. A recalled line (0x00966580) replaces
  the text only when it differs (strcmp): everything deleted, the line inserted as if typed (the numeric filter
  skipped), then a handler at +0x3A8 (0x009654E0; not identified, not run by us). SetHistoryLines (0x00966FD0) keeps
  the slots that still fit and clamps the cursor; ClearHistory (0x00964720) empties all and puts the cursor at 0.
  ChatFrameEditBoxTemplate has `historyLines="32"`; ChatEdit_OnEnterPressed calls AddHistoryLine with each sent line.
- openwow: `ow::ui::EditHistory` and `InputRouter::editKey`; the host passes Shift/Ctrl/Alt with each key
  (`KeyModifiers`). Seen in the world (nested X, 2026-11-12): two lines said, Alt-Up gave the second then the first.

## The world's input (T-0326)

The world is a frame too: `WorldFrame` (WorldFrame.xml, type `WorldFrame`, `CGWorldFrame` 0x004FABD0) sits in
strata WORLD (0), the lowest, and registers itself for keys, the mouse and the wheel (`CSimpleFrame_EnableEvent`
0x0048F6A0 with 1, 2, 3). CSimpleTop hands every input event to the frames registered for its kind, **strata by
strata from the top**, until one takes it: key down `0x004943C0` (a hook at +0x1248 first), key up `0x00494490`,
mouse motion `0x004945A0` (the frame that takes it is the mouse focus, +0x78, with OnLeave/OnEnter). So the world
- the camera, movement, clicking units - gets exactly what no frame above it takes. Two details:

- a key's release goes to whoever took its press (`top + 0x80 + key * 4`), never to anyone else;
- while the world drags the camera the frames get no motion (the capture flag, +0xD0C).

openwow (`ow::app::GameUi`, game_ui.cpp): every SDL event goes to `ui::InputRouter` first; the world (the
interim HUD's targeting and keys, the player's polled movement keys and mouse) sees an event only when no frame
took it - no mouse frame under the pointer, no edit box with the focus, no keyboard frame. The keys and buttons a
frame took stay the frames' until released (`GameUi::holdsKey`, `heldButtons`), and while an edit box has the
focus every key is the box's. Not yet: key bindings (Bindings.xml; the world's keys are still our fixed WASD),
OnMouseWheel, and the world's own frame (`WorldFrame` is laid out but has no mouse handling of its own).

## Units (T-0327)

The unit functions (`src/ui/src/unit_api.cpp`) read the objects through `ui::GameWorld` (`game_world.hpp`), which
the app implements over the session and the HUD's targeting (`app::HudWorld`). Each resolves its token, finds the
object (the object manager's unit lookup, type mask 8) and reads the unit fields at `CGUnit_C+0xD0` (field 6 on).

**Tokens** (`0x0060ABF0`, case-insensitive). A base, then any number of suffixes:

| base | GUID |
|---|---|
| `player` | the active player |
| `pet` | the player's `UNIT_FIELD_CHARM`, else `UNIT_FIELD_SUMMON` |
| `vehicle` | the player's vehicle (vfunc `+0x40`) |
| `target`, `focus`, `mouseover`, `npc` | `0x00BD07B0`, `0x00BD07D0`, `0x00BD07A0` (only while it is an object or a group member), `0x00BD07A8` |
| `partyN`, `partypetN`, `raidN`, `raidpetN`, `bossN`, `arenaN`, `arenapetN`, `commentatorN` | the group's lists |
| `questnpc`, `none` | the quest giver; -1 |

Suffixes (`0x0060AAA0`, a `-` before each is skipped): `target` (the player's is `g_targetGuid`, anyone else's
`UNIT_FIELD_TARGET`) and `pet` (only after the player, a group member or with the GM flag). Anything else, or a
suffix that does not parse, is tried as a **name** (`0x0060A630`): the player's, the party's/raid's/arena's, then
their pets', up to 0x30 characters before a `-target`/`-pet` suffix. A token that parses but names nobody is
GUID `0xFFFFFFFFFFFFFFFE`, which no object has (UnitName answers nil, nil for it and for 0).

**The functions**, where they differ from "read the field": UnitHealth and UnitPower answer 0 for a unit
showing the Feign Death flag (`UNIT_DYNAMIC_FLAGS & 0x20`) unless it is us or our group (`0x00512A30`); UnitPower
answers another type than the unit's own (`UNIT_FIELD_BYTES_0` byte 3) only for the player, and divides by
`0x00AF5220` (rage and runic power by 10, happiness by 1000); with `predictedHealth`/`predictedPower` on (the
defaults, `0x00BD0A04`/`0x00BD0A08`) the client reads `CGUnit_C+0xFB0`/`+0xFB4`: health is copied there on
every change (`0x0073F330`), power is regenerated locally between updates (docs/re/power-prediction.md; not done yet: we show the field).
UnitLevel answers -1 (the skull) for a creature with type flag 0x4 (`0x00715D70`) or a unit hostile to us
(reaction <= 1) ten or more levels above us; the client also lowers it while we are drunk. UnitName,
UnitClass, UnitRace and UnitSex take the exact token `"player"` from the selected character (`0x006B1060`...).
UnitClassification is the creature record's rank ("normal" "elite" "rareelite" "worldboss" "rare" "trivial",
`0x00AD21BC`) unless `UNIT_FIELD_PETNUMBER` is set. UnitIsUnit is true for two equal tokens before it resolves
them. UnitIsFriend is CGUnit_C::IsFriendlyTo, or "player" against ourselves or the group without objects.

**Events.** The event names are a table by id (`0x00C24EB0`, filled by `0x00608880`); `0x0081B530` fires one by
id. The ids below 0x8E are the unit fields counted from the first unit field: `UNIT_HEALTH` is 18 because
`UNIT_FIELD_HEALTH` is field 6 + 18. A unit the UI shows has a role mask at `CGUnit_C+0xA90` (1 self, 2 pet,
0x10/0x20 party and its pets, 0x100/0x200 raid, 0x1000 target, 0x2000 focus, 0x4000 arena; `0x007158C0` adds,
`0x00715900` removes, `0x00720960` recomputes); while it has one, `0x00614190` keeps a CMirrorHandler on every
field with a name (two words for the GUIDs 0, 2, 6, 0xC; seven for the power-regen arrays 0x7D and 0x84, both
`UNIT_MANA`; one otherwise). After a values block `0x004D5150` calls each handler whose bytes differ from the
snapshot taken before it (`0x004D52B0`), and `0x0060C240` fires id = offset / 4 once for each token the unit
answers to (`0x0060BB70`: player, vehicle, pet, party/raid/arena/boss, target, focus, npc - never mouseover).
Unchanged values fire nothing. `GameUI_SetTarget` fires `PLAYER_TARGET_CHANGED` (0x9D) after the new target is
set; a player's name query answering fires `UNIT_NAME_UPDATE` (0x90, `0x00512B00`).

We compare once a frame instead of once a values block (`ui::UnitEventWatch`), so two changes within a frame fire
one event; FrameXML's handlers read the values then, which are the same. We also fire `UNIT_NAME_UPDATE` when a
creature's record arrives: the client asks for it when the unit is made, we when it gets a role. FrameXML is
loaded once the player's object is in (`main.cpp` `WorldUi::framesReady`), so `PLAYER_ENTERING_WORLD` finds it.

**Status bars** (`CSimpleStatusBar`, LoadXML `0x00961E30`): `<BarTexture>` goes in the bar's `drawLayer`
(ARTWORK) with its four corners pinned to the bar (`0x00961720`); `<BarColor>` and SetStatusBarColor are its
vertex colour; `minValue`/`maxValue` must be within +-1e12 and less than 1e12 apart ("Min or Max out of range",
"Min and Max too far apart"). We draw the texture cut at the value's share of the range, texture coordinates
with it (`DrawList::addFrame`); the client's update (SetValue is vfunc `+0xE4`) has not been read, so vertical
bars and SetRotatesTexture are not done.

Auras (UnitAura/UnitBuff/UnitDebuff, `UNIT_AURA`; T-0345): [`unit-auras.md`](unit-auras.md).

**Portraits** (SetPortraitTexture `0x006113E0`, T-0343): the client clears the texture first (`Script_SetPortraitTexture @ 0x006113E0`), then either renders the unit's model into a 64x64 "Portrait1" texture (`0x00619580`, type-0 M2 camera for a portrait), loads a BLP by icon path (`0x00619330`, "Portrait2"), or picks one of the pre-rendered `Interface\CharacterFrame\TemporaryPortrait-*` images: `<sex>-<race ClientFileString>` for a cached player (`0x00618180`, sex strings at 0x00AD6628, race table 0x00AD3448), `Pet` or `Vehicle-Organic`/`Vehicle-Mechanical` for a group member (`0x00618230`). PortraitButton (`0x00616E80`) fires 0x91/0x92 (UNIT_PORTRAIT_UPDATE/UNIT_MODEL_CHANGED) when a render completes. We have no render-to-texture: a Texture with a live unit gets a `Region::portrait` copy that `UiModelScenes` draws straight into the region's rectangle, with the pre-rendered paths as the fallback when the unit has no object; those events are not fired.

UnitSelectionColor (`0x0060DA00` -> `0x00521BF0` with its name flag 0, T-0344; docs/re/unit-names.md) colours
TargetFrame's name background and matches the original's digits live.

Not yet (filed): the target's name cut with
"..." instead of wrapped, predicted power, focus and the group tokens. T-0346 follow-ups: the
`PLAYER_UPDATE_RESTING` event on a live PLAYER_FLAGS change, the PvP icon (`UnitIsPVP` is still nil), the combat
swords (the `PLAYER_ENTER_COMBAT`/`PLAYER_REGEN_*` states) and locally regenerated power.

## Loot (T-0331)

The client's loot window is its own copy of the server's loot (`ui::LootFrame`, `loot_frame.hpp`), not the
server's 18-row table (`g_lootTable 0x00C9D340`, client::Session::lootWindow). `LootFrame_Open` (`0x005896B0`)
packs the table's rows to the front of 18 rows at `0x00BFA690` (32 bytes: pending +0, itemId +4, displayId +8,
count +0xC, suffix +0x10, property +0x14, the table slot +0x18, slot type +0x1C). Every Lua slot number counts the
money first: slot 1 is the money while `g_lootFrameMoney` is not 0, the rows follow. Taking the money
(`LootFrame_LootSlot 0x00589140`) or the server clearing it (`0x00589100`) sets it to **-1**: the row stays
(GetNumLootItems still counts it; LootSlotIsCoin is nil, the texture nil, the name "").

| function | answer |
|---|---|
| GetNumLootItems (`0x00588190`) | the last row with an item, plus the money row |
| GetLootSlotInfo(slot) (`0x00588570`) | texture, name, quantity, quality, locked. Money: `Interface\Icons\INV_Misc_Coin_0x` by amount (`0x007E7CC0`: <10 _05, <100 _06, <1000 _03, <10000 _04, <100000 _01, else _02) and `GOLD_AMOUNT`/`SILVER_AMOUNT`/`COPPER_AMOUNT` for each non-zero part joined by "\n" (`0x007E7D80`); 0, 0, nil. Item: `Interface\Icons\` + the row's ItemDisplayInfo icon, its cached name with the random property's suffix (`0x00706D70`, ITEM_SUFFIX_TEMPLATE "%s %s" over ItemRandomProperties.dbc, or ItemRandomSuffix.dbc for a negative id), count, cache quality (-1 while not cached), 1 for slot type 3 |
| GetLootSlotLink(slot) (`0x0061E290`) | `<quality escape>|Hitem:id:0:0:0:0:0:property:suffix:level|h[name]|h|r`; nil for money or an item not cached |
| LootSlotIsItem / LootSlotIsCoin | 1 or nil |
| LootSlot(slot) (`0x00589140`) | money: CMSG_LOOT_MONEY, -1, LOOT_SLOT_CLEARED 1, closed when empty. Item: slot type 1 error 0x1BB, 3 error 0x252, 2 OPEN_MASTER_LOOT_LIST; not cached: nothing; bind on pickup (bonding 1, quality > 1, flag 0x800 clear, type not 4): LOOT_BIND_CONFIRM with the slot; else CMSG_AUTOSTORE_LOOT_ITEM with the **table** slot |
| ConfirmLootSlot(slot) (`0x00589300`) | the row LOOT_BIND_CONFIRM asked about (`0x00ACEE24`) only |
| CloseLoot([error]) (`0x005888B0`) | `LootFrame_Close`: CMSG_LOOT_RELEASE, LOOT_CLOSED; a true `error` shows ERR_LOOT_NO_UI (0x90) while a window is open |

**Events.** `LOOT_OPENED` (0xF9) waits until every row's item is in the item cache (`0x00589460` counts them down,
`0x00BFA688`); its argument is 0, or 1 when auto-loot (`0x00588F90`) left something. `LOOT_SLOT_CLEARED` (0xFA)
when the server removes a row (`0x00589920`; the row empties in place) or the money goes (1); a window with nothing
left then closes and releases. `LOOT_SLOT_CHANGED` (0xFB, `0x00589A30`) refills the row of that table slot (or the
first free one) once cached. `LOOT_CLOSED` (0xFC) from `LootFrame_Open(0)`. LootFrame's own OnHide calls CloseLoot.

**Auto-loot.** The right-click decides it (`0x00513700`): `autoLootDefault`, flipped while AUTOLOOTTOGGLE (shift by
default) is held; it is kept at player `+0x18E8` (Session::interact's `autoLoot`) and `0x00588F90` takes the money
and every item of slot type 0 or 4 when the window opens, asking about the first bind-on-pickup one.

We follow the session's window once a frame (`LootFrame::sync`); the client acts per packet, with the same
events in the same order within one. The kind-2 game errors are UI_ERROR_MESSAGE with the GlobalStrings value:
LootSlot's 0x1BB/0x252 (`GameError_Show 0x005216F0`, error table 0x00AC8AF0) and CloseLoot's 0x90. Item names and
links carry the random-property suffix (T-0503). Starting to walk, strafe, turn or jump while looting closes the
window with its release (`Session::updateMover`, the client's move starters 0x0072E5D0 etc); turning the mouse does
not.

**Under the mouse.** `lootUnderMouse` defaults to "1" in the client (and ours), so FrameXML's LootFrame_OnEvent puts
the window's top left at GetCursorPosition / its effective scale, -40, +20 instead of showing it as a UI panel.
GetCursorPosition (`0x00510A10`) is CSimpleTop's mouse (+0x1224, +0x1228) in screen units, 768 high from the bottom
left (614.4, 384 at the middle of 1920x1200 in the original and ours, T-0347). It answered 0, 0 in ours before, which
put the window at the left edge with the portrait cut off. A test script's `hover(x, y)` now moves the frames' mouse
too.

**Live comparison (T-0503, 2026-12-01).** One Young Wolf corpse (`0xf13000012b007028`, Owplain) looted by ours, then
by the hooked original, then taken by ours: both answered `GetNumLootItems` 1 and `GetLootSlotInfo(1)` =
`INV_Misc_Bone_06`, "Chipped Claw", 1, quality 0, locked nil, the same `item:7074:...:10` link, and LootButton1Text's
colour 0.6157 grey; the drawn rows match (icon, name, grey text, frame and portrait; recipe in docs/TESTING.md
"LootFrame against the original"). An earlier corpse gave the same two rows (Ruined Pelt, Broken Fang) in both. With
LootFrame's effective scale 0.9 both put the top left at (cursor x / 0.9 - 40, cursor y / 0.9 + 95), the top clamped
to at least 350: ours (614.4, 384) -> (642.67, 521.67), the original (1005.44, 85.12) -> (1077.16, 350). Taking the
claw in ours fired LOOT_SLOT_CLEARED(1), LOOT_CLOSED (the last item) and ITEM_PUSH(0, its icon), and the claw was in
backpack slot 3.

**Group loot (T-0338).** The roll windows (GroupLootFrame1..4) read the session's pending rolls through
GetLootRollItemInfo (`0x005889D0`: texture, name, count, quality, bind-on-pickup, canNeed/canGreed/canDisenchant from
the vote mask, the three LOOT_ROLL_INELIGIBLE_REASONn numbers, the disenchanting skill), GetLootRollItemLink,
GetLootRollTimeLeft (ms; a roll past its time gives the negative difference as an unsigned 32-bit number) and answer
with RollOnLoot / ConfirmLootRoll; the master looter's list is GetMasterLootCandidate / GiveMasterLoot, its rows the
same Lua slot numbers as above. The events and the rules: docs/protocol/loot.md "Group loot".

## Bags (T-0332)

The container, inventory and cursor functions (`inventory_api.cpp`) read the objects (`ui/inventory.hpp`). The
player's inventory is `PLAYER_FIELD_INV_SLOT_HEAD + 2 * slot` (the client's `CGPlayer+0x18F4` array): equipment
0..18, bags 19..22, backpack 23..38, bank 39..66, bank bags 67..73, buyback 74..85, keyring 86..117, tokens 118..149.
A bag item's slots are its `CONTAINER_FIELD_SLOT_1 + 2 * slot`.

**Container ids** (`0x005D7380`): 0 the backpack (16 slots, `0x009F1950`; slot + 23), -1 the bank (28, `0x00A1ADD8`;
slot + 39), -2 the keyring (32, `0x00A1ADD0`; slot + 86), 1..4 the bags in inventory slots 19..22, 5..11 the bank's
(67..73) only while a banker is open (`0x005D6F20`, `0x00BEB9A0`). `ContainerIDToInventoryID` gives 20..23 and
68..74. `GetContainerItemInfo` (`0x005D7A90`): `Interface\Icons\` + the icon, `ITEM_FIELD_STACK_COUNT`, locked (item
`+0x394` bit 0: on the cursor or moving), the cache's quality (-1 uncached), readable (`ITEM_FIELD_FLAGS` 0x200),
lootable, the link (`0x0061E290`).

**Moving** (`0x006DF890`): an empty cursor takes the clicked slot's item (`PickupContainerItem` `0x005D7FF0`,
`PickupInventoryItem` `0x005EA5F0`), a full one is put down there: between two of the player's own slots
`CMSG_SWAP_INV_ITEM` (0x10D: u8 dst, u8 src), else `CMSG_SWAP_ITEM` (0x10C: dst bag, dst slot, src bag, src slot), a
bag being the inventory slot of the bag item and 255 the player (`Player_BagIndexOf`). `PutItemInBackpack`
(`0x005E8D30`) stores the cursor's item with `CMSG_AUTOSTORE_BAG_ITEM` (0x10B: src bag, src slot, dst bag) and
answers 1 - the backpack button opens the bag only when it answers nil. The server moves the fields, or answers
`SMSG_INVENTORY_CHANGE_FAILURE`.

**Using items (T-0349)**: `UseContainerItem` (`0x005D8650`) and `UseInventoryItem` (`0x005EA630` -> `0x005E8A60`)
empty the cursor first (`0x00519280(1, 1)`), repair with the repair cursor, and (the container one) sell at an open
vendor. Then `UseContainerItem` decides by **Item.dbc's** inventory type (`0x00707280`, not the cache's): non-zero,
and the cache record missing or without a start quest (+0x18C), the item is put on (`0x006DFEE0`); else it is used.
`Item_Use` (`0x00708C20`), in order: nothing for a bag (`OBJECT_FIELD_TYPE` 0x4), a locked item or one the cache
lacks; a wrapper (flags 0x200); a start quest -> `CMSG_QUESTGIVER_QUERY_QUEST` with the item's guid; the arena's
rules; `0x006DC3F0` "may the player use it" (level +0x38, class mask +0x2C, race mask +0x30 -> `ERR_CANT_USE_ITEM`
0xA9; the proficiency table `0x00C9D4F0` by item class, when it has a mask -> `ERR_PROFICIENCY_NEEDED` 8; skill
+0x3C/+0x40 unless flags 0x20040000; spell +0x44 or a higher rank; honor rank, city rank, reputation); page text
(+0x180 or `ITEM_FIELD_FLAGS` 0x200) -> the item text frame; lost control -> `ERR_CLIENT_LOCKED_OUT`; flags 0x4 ->
`CMSG_OPEN_ITEM` (0xAC: u8 bag, u8 slot; `0x006DCD70`); 0x2000 a charter; no use spell: nothing; an Item.dbc
inventory type and not worn by us in slots 0..22 -> `ERR_MUST_EQUIP_ITEM` (0xAB); charges used up ->
`ERR_SPELL_FAILED_S` with `SPELL_FAILED_NO_CHARGES_REMAIN`; bonding 3 and not soulbound -> `USE_BIND_CONFIRM`
(0x111) and nothing sent; else the cast with the item (`0x0080DA40`). Ours: `ui` `useContainerItem`,
`useInventoryItem`, `GameWorld::useItem` -> `app::SpellBar::useItemAt`. T-0368 added the item text frame (its Lua
API and its `ITEM_TEXT_BEGIN`/`READY`/`CLOSED` events from `SMSG_ITEM_TEXT_QUERY_RESPONSE`), the bind-on-use
confirmation (`USE_BIND_CONFIRM`, `ConfirmBindOnUse`), the banker's `BANKFRAME_OPENED`/`CLOSED` and
`GetItemInfo("name")`/`item:` links. Still logged and not done: an empty wrapper's cursor branch and a charter;
still not checked: the arena's rules, lost control, a use-spell enchantment, durability/disarm, charges and
shapeshift form.

### Item text pages (T-0535)

The ItemTextFrame Lua entries are at `Script_ItemTextGetPage 0x00589B50` (page + 1), `GetText 0x00589B90`
(the buffer `0x00BFAA00`), `HasNextPage 0x00589D70`, `PrevPage 0x0058A110`, `NextPage 0x0058A150` and
`CloseItemText 0x0058A400`. Ghidra creates no function at the two page entries - only the registration
table (`0x00ACEef4`/`0x00ACEefc`) references them - but their instructions are unambiguous. The frame's state
is the item guid at `0x00BFC948/4C`, the 0-based page at `0x00BFC940`, a flag at `0x00BFA9F8`, and a table
at `0x00BFC960`: its first dword is the item's first PageText.dbc id (from the item's vtable `+0xDC` in
`0x0058A1A0`), and dword `page + 1` is the next page id, filled from the page record's `+8`.

`HasNextPage` and `NextPage` require a non-zero guid, a zero `0x00BFA9F8`, and `[0x00BFC960] + 4 + page*4 > 0`;
`NextPage` then increments the page and calls `0x00589E90(guid, 1)`. `PrevPage` needs the same first two
guards and `page > 0`; it decrements and makes the same call. `0x00589E90` (`ItemTextFrame_ReadPage`) either
reads the whole text by guid through `0x0067F4C0` (the `0x00BFA9F8` branch) or looks up page id `[page]` in
PageTextCache through `0x0067E3E0`, writes the record's next-page id into `[page + 1]`, parses its `+4` text
with `0x00579590` into `0x00BFAA00`, and fires `ITEM_TEXT_READY` (`0x116`). With `0x00BFC95C == page + 2` it
also grows the table with `0x004E1BD0((page + 2) * 2)`. `0x0058A1A0` opens the frame for a new item: it clears
the page, the table's first two dwords and the text, takes the page-text flag from the item's `+0x3C` bit 9
when the item has the page-text bit, and fires `ITEM_TEXT_BEGIN` (`0x114`) or `ITEM_TEXT_CLOSED` (`0x117`);
`0x0058A450` closes it when that item is destroyed.

`SMSG_ITEM_TEXT_QUERY_RESPONSE` (`0x244`, handler `0x00635A40`) is only `u8 flag`, then - when the flag is 0 -
`u64 guid` and a NUL-terminated text of at most 8000 bytes. A non-zero flag means the item has no text and
the handler stops there: it carries neither page ids nor a next-page bit. Our `net::ItemTextResponse::more`
is that flag, and `Session::onItemTextResponse` drops such answers, so it cannot drive paging either.

**Our client keeps no page state.** `ItemState::ItemTextState` holds only the answered text, the item and its
material; `page` stays 0, `hasNext` stays false, and ItemTextNextPage/PrevPage do nothing. Implementing the
client's chain needs PageText.dbc rows and the page cache, neither of which we load. The test's
`ItemTextNextPage() ItemTextPrevPage()` stays at page 1; that is the documented state, not a counter with an
unverified flag.

**Putting on** (`0x006DFEE0`): the item goes on the cursor (`0x00520770`, `CURSOR_UPDATE`) and `0x006DFC40` equips
the cursor's item: one from the player's slots 0..22 only leaves the cursor; a bind-on-equip one (bonding +0x178 ==
2) that is not soulbound (`0x00708520`: `ITEM_FIELD_FLAGS` bit 0, or an enchantment's flag) and that the player may
use (`0x006DC3F0`) is **asked about**: a free entry of the pending table (`0x00C9EB6C`, 0x20 each: source
container guid, destination container guid, source slot, destination slot, entry, item; found by `0x006DF850`) is
filled and `AUTOEQUIP_BIND_CONFIRM` (0x110) fires with its index - nothing is sent and **the cursor keeps the
item**. Else Item.dbc class 6 (`0x00707220`) is `CMSG_SET_AMMO` (0x268: u32 entry), the rest `CMSG_AUTOEQUIP_ITEM`
(0x10A: u8 bag, u8 slot) with the item locked, and the cursor is emptied. `Player_DropItem` (`0x006DF890`) asks
the same way with `EQUIP_BIND_CONFIRM` (0x10F) when exactly one of the two places is a worn slot (the player's 0..22
or bank bag slots 67..73), about the item at the other place. FrameXML shows the `EQUIP_BIND` / `AUTOEQUIP_BIND`
popup with the index as its data; `EquipPendingItem(index)` (`0x0051A530`) and `CancelPendingEquip(index)`
(`0x0051A5C0`) both go to `0x006E01A0(index, accept)`: accepted, the move runs again with noConfirm; cancelled, the
two items are unlocked; either way the entry is cleared. Ours: `ui::PendingEquip` in the script environment,
`move`, `autoEquip`, `autoEquipCursor`, `bindCheck` in inventory_api.cpp, `ui::itemUseError`. Checked live against
the original (2026-11-11, Owcastbar, Rat Cloth Belt 2283): right click -> `AUTOEQUIP_BIND_CONFIRM 0`, popup
`AUTOEQUIP_BIND` with data 0, `CursorHasItem()` 1; Cancel leaves the item on the cursor; dragged onto the waist
slot -> popup `EQUIP_BIND`, data 0; Okay in ours -> worn, and bound in the server's `item_instance`.

**The server's refusal** (`SMSG_INVENTORY_CHANGE_FAILURE` 0x112, in `0x006E2E90`): the error byte goes through
`0x00753BB0` to a game error (every one display kind 2, `UI_ERROR_MESSAGE`; 0, 0x51 and 0x53 show nothing; an
unnamed one is `ERR_BAG_FULL`), errors 1 and 0x57 with the packet's level for `%d`; both items are unlocked
(`0x00513770`). Ours: `net::inventoryErrorKey` (the table, extracted from the binary), a `ChatError` line from
`Session::onInventoryChangeFailure`. Seen live: "You must reach level 7 to use that item.", "You do not have the
required proficiency for that item.".

**Item cooldowns**: `GetContainerItemCooldown` (`0x005D7D90`), `GetInventoryItemCooldown` (`0x005E7E60`) and
`GetItemCooldown` (`0x00510FC0`) answer start, duration, enable from `0x008090C0` (the use spell and the entry
through `0x00807980`, docs/re/spell-rules.md "Cooldowns"). Before that: the record's charges for the use spell
(`0x00706F40`: the first ItemStats spell with an id and trigger 0, +0x128) and the item's own
(`0x00707DC0`, `ITEM_FIELD_SPELL_CHARGES` of that index) - the container function answers 0, 0, 0 when the record's
are positive and none are left, the inventory one when the item has no use spell or the record's are non-zero and
none are left. `GetItemCooldown` takes an entry, a link or a cached item's name (`0x00709DE0`; by name not done).
`BAG_UPDATE_COOLDOWN` is event 0x13C, fired by `0x005D6F10`, which the spell handlers call right after
`0x0053BAC0` (`ACTIONBAR_UPDATE_COOLDOWN` 0xB3, `SPELL_UPDATE_COOLDOWN` 0xF4) wherever one of the player's
cooldowns changes; ours fires the three when `client::SpellState::cooldownChanges` moved (`ui::ActionWatch`).
Checked live against the original: a Minor Healing Potion drunk from the bag answers `start 60 1` at once in both
(the original fired the three events twice, for the GO and for the cooldown event; ours once per frame).

**`GetItemInfo`** (`0x00516C60`; an entry, a link, or a cached item's name): 11 values from the item cache only
(a missing record is not asked for; nothing is returned): name (with its suffix, `0x00706D70`), link, quality,
item level, required level, ItemClass.dbc's name (+0xC), ItemSubClass.dbc's verbose name or else its display name,
the stack size (+0x5C), the equip location (`0x00AC7FD8` by inventory type: "", `INVTYPE_HEAD`, ...), the icon
(`Interface\Icons\` + ItemDisplayInfo's icon, `INV_Misc_QuestionMark` without one) and the sell price (+0x24).
`GetItemInfo(118)` and `(6948)` are identical in ours and the original (2026-11-11). By name: not done.

`InCinematic` (`0x00516760`) is 1 while `0x00BD07FC` is set, else nil; StaticPopup_Show asks it for every popup.

**Events**: `BAG_UPDATE` (`0x005D7070`: 0, -2 and -4 for the player's own slots, n for bag n) and
`PLAYER_EQUIPMENT_CHANGED` (slot + 1[, 1 when filled]; `0x006DEDD0`), `PLAYERBANKSLOTS_CHANGED`, `PLAYER_MONEY`
(`0x006DA070`), from the fields once a frame (`ui::InventoryWatch`; a stack's count counts too);
`UNIT_INVENTORY_CHANGED` from a player's `PLAYER_VISIBLE_ITEM` range (`0x00614190`'s player watcher, 0x98 bytes).
At world entry the original signals `BAG_UPDATE n` once for each equipped bag, empty or not, after
`PLAYER_ENTERING_WORLD` (observed with an event-logging add-on: Owdk's four bags 1, 2, 3, 4; Owhunt's quiver 1;
not the player's 0/-2/-4); the signals come from the container callbacks (`0x005D9600` a container's slot fields,
`0x005D7320` an item's create or stack change -> its container, `0x005D9790`/`0x005D9B40` the player's slots), all
through `Container_SignalBagUpdate`. `InventoryWatch`'s first look fires the same (T-0477).

**`GetInventoryItemCount`** (`0x005E9E40`, T-0477): slot 0 (ammo) the carried count of `PLAYER_AMMO_ID`
(`0x00754D00`), 1 without ammo; an empty slot 1; a container in slots 0..22 whose ItemSubClass.dbc display flags
(record +0x14) have 0x4 (Soul Bag 1/1, Quiver 11/2, Ammo Pouch 11/3) the stacks it holds, any other container 0;
any other item its stack count. FrameXML's bag buttons show a count > 0, so a bag shows none and a quiver its
arrows (checked against the original: Owdk 0 0 0 0, Owhunt 196 1 1 1, ammo 196).
Event arguments are typed (`ui::EventArg`): the client's `%d` arguments are Lua numbers - FrameXML compares them.

**Start-up add-ons** (`0x005F84A0`): before `VARIABLES_LOADED` the client loads every add-on whose TOC is not
`LoadOnDemand: 1`; of the shipped ones that is `Blizzard_TokenUI` (checked live: loaded at login, `TokenFrame` there,
which CharacterFrame shows and hides). `IsMouseOver` (`0x0049E100`) tests the mouse against the frame's rectangle
grown by its offsets; the character button opens CharacterFrame only through it.

**The backpack's currencies (T-0472)**: `GetBackpackCurrencyInfo(index)` (`0x005B0A90`) answers name, count,
extraCurrencyType, icon, item id of the index-th watched currency (`0x005B0340`): CurrencyTypes.dbc's rows in record
order (id +0, item +4, category +8, bit +0xC), a row counting when its bit (1..64) is set in the player's
`PLAYER_FIELD_KNOWN_CURRENCIES` and in the CVar `currencyTokensBackpack1` (bits 1..32, `0x00BD09FC`) or
`currencyTokensBackpack2` (33..64, `0x00BD0A00`); both CVar ints at +0x30. Arena points (item 43307) count
`PLAYER_FIELD_ARENA_CURRENCY` with type 1, honor (43308) `PLAYER_FIELD_HONOR_CURRENCY` with type 2, the rest the
token's `ITEM_FIELD_STACK_COUNT` in the currency slots 118..149, type 0; no such row or an uncached item: five nils.
`OpenBackpack` calls it through `BackpackTokenFrame_Update` (Blizzard_TokenUI); while it was missing, the error
stopped `OpenAllBags` (Shift-B, Shift-click on the backpack) after the backpack, so bags 1..4 never opened. The bag
keys (B `TOGGLEBACKPACK`, F8..F11 `TOGGLEBAG1..4`, Shift-B `OPENALLBAGS`, `TOGGLEKEYRING`) run FrameXML's bindings
(`app/game_ui.cpp` `isActionCommand`). The rest of the token UI's functions (`GetCurrencyListInfo`...) are not in yet.

T-0368: the in-flight item lock (item +0x394; `ITEM_LOCK_CHANGED`/`ITEM_LOCKED`/`ITEM_UNLOCKED`, released by a
refusal's two guids or by the item moving), the bank, `USE_BIND_CONFIRM`, readable items, item functions by name.
Not yet: the character model and portraits, the stats (`UnitStat`...), wrapped items' cursor branch and charters.

## The spellbook's rank number (T-0563)

`FUN_0053B540` (0x0053B540) reads the spell record's name at `+0x224` and returns the number in its rank text: it
scans the string and returns the **first contiguous decimal digit run**, stopping at the first non-digit after it; 0
when there is no digit. `FUN_0053B5A0` (0x0053B5A0) returns that number, or the spell's `+0x9C` field when it is 0.
Used by the spellbook sort/add paths (0x0053C8B0, 0x00541DF0, `SpellBook_AddSpell` 0x00542030) and by name/rank
lookups. `ow::app::spellRankNumber` is the one client-backed implementation (`src/app/include/ow/app/spellbook.hpp`),
used by the spellbook sort and by macro `/cast Name(Rank N)`.

## What `ow::ui` does not do yet

Frames have their Lua tables, per-type method tables, `<Scripts>` handlers that are compiled and run in
the client's order (children before parent), and the glue API the shipped GlueXML calls. Still missing:

- SimpleHTML's hyperlinks and per-style font methods (above).
- The Model frames' lights, position and facing (SetLight, Add*Light, SetPosition, SetFacing: the character
  screens'), their alpha, and their place among the strata (the scene goes under the whole 2D layer); the
  M2 renderer's transparent batch order and two-texture batches, which the login background needs to look
  like the original's (T-0298, T-0299). The character screen lists, selects and enters the world (above) but
  draws no character model, and the realm list, create, delete and rename are not wired; the interim front end
  is still the default (T-0361). Drag, StartMoving/StopMovingOrSizing and clamping to the screen are in (T-0504);
  sizing (the frame's sizing flag and OnSizeChanged from a drag) is not.
- The **game** UI (`Interface\FrameXML`) is drawn over the world and takes the input first (`openwow --login`,
  T-0326; "The world's input"); PlayerFrame and TargetFrame read the units (T-0327, "Units"), but there are
  no portraits or auras yet, and the minimap draws only its terrain (T-0340, docs/re/minimap.md); chat is ChatFrame1's (T-0329, docs/re/chat-frame.md). Animation groups and their scripts run from
  `<Animations>` and the Create* API (T-0337); `owtool ui load 'Interface\FrameXML\FrameXML.toc' --game
  --enter-world` has no animation-related Lua error. With `--game --enter-world --character ...` the remaining
  Lua errors come from no player object behind the unit API (GetRestState; T-0327; LanguageMenu's
  GetNumLanguages answers nothing without one).
- `seterrorhandler` exists but does not route to a protected-call handler (T-0101 taint).
- CreateFontString/CreateTexture now take a
  layer, a font object and a virtual region template (T-0480). ScrollFrame ranges, offsets and clipping exist
  (T-0479), but the range-changed handler fires from the Lua call rather than the later draw pass, and a host
  Minimap/Model painter inside a scroll child would not be clipped.
- Regions created by a handler are real frames' regions (`Widget::regions()`), not frames, so
  `EnumerateFrames` does not see them - the client counts regions separately too.
- The add-on checks (dependencies, `## Interface`, SavedVariables) and taint on templates (the
  client lets a secure template replace a tainted one of the same name).
