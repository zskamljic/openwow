# Roadmap

Status per component: `—` not started · `wip` in progress · `basic` works for common cases ·
`parity` matches the original (verified) · `n/a`.

Milestones are ordered by dependency. Within a milestone, items can be worked on in parallel.
The live, fine-grained task list is kept by the agents. This file is the durable overview, so update it
when a component changes status.

## M0: Infrastructure

| Component | Status | Notes |
|---|---|---|
| Repo, CMake, presets, doctest | basic | C++23, GCC 16 / Clang |
| AzerothCore test-server scripts | basic | `tools/server.sh`; account `openwow`/`openwow` (GM 3) |
| Run original client under Wine without writing to it | basic | `tools/run-original.sh` overlay dir |
| Hook launcher plus DLL (mingw, injection, logging) | basic | `docs/re/hook.md`; first detour: CreateFileA |
| Hook: packet logger (pre-crypto, both directions) | basic | `captures/*.owpk`, `owtool pkt dump`; misses AUTH_CHALLENGE |
| Hook: Lua command channel (drive the original without a GUI) | basic | `tools/orig-lua.sh` |
| Hook: frame capture (screenshots on GNOME Wayland don't work otherwise) | basic | `tools/orig-capture.sh`; idle-logout prevention for automated sessions |
| Persistent Ghidra project plus query tool | basic | `tools/ghidra.sh q …` (~6 s per batch) |
| Ghidra symbol import/export scripts | basic | `tools/ghidra.sh import|export|check`; lossless round trip verified, `re/types/*.h` parsed too |

## M1: Data foundations

| Component | Status | Notes |
|---|---|---|
| MPQ VFS (archive chain) | basic | merged listfile index (ls 0.25 s); custom patch-?.MPQ support; exact priority to confirm (T-0026) |
| CVars plus `WTF/Config.wtf` | basic | `ow::core::CVarRegistry`: typed access, save-group flags, change callbacks; `SET name "value"` verified byte-for-byte against the client's own files; docs/re/cvars.md |
| DBC loader plus 12340 schemas (all 246 DBCs) | basic | generic WDBC reader, zero-copy views, 16 locales, schemas for all 246 DBCs verified against 12340 client headers |
| BLP1/BLP2 decoding | basic | BLP2 only: palettised (0/1/4/8-bit alpha), BC1/BC2/BC3, BGRA; docs/formats/blp.md; no JPEG in 3.3.5a. `owtool blp info`/`topng`/`scan` |
| Locale/string handling (GlobalStrings, `.lua` locale) | — | |

## M2: Network (headless first)

| Component | Status | Notes |
|---|---|---|
| Auth: logon challenge/proof (SRP6), reconnect | basic | `owtool auth`; works against AzerothCore; no reconnect, PIN or version hash yet |
| Realm list | basic | docs/protocol/auth.md |
| World socket: header crypt, SMSG_AUTH_CHALLENGE / CMSG_AUTH_SESSION, addon info | basic | docs/protocol/world.md |
| Character enum/create/delete | wip | enum done; create/delete not yet |
| Enter world, update object parsing (create/values/movement/out-of-range) | basic | docs/protocol/update-object.md; field layout extracted from Wow.exe and confirmed against the client's own reader (T-0025) |
| Movement packets (MSG_MOVE_*, SMSG_MONSTER_MOVE, SMSG_DESTROY_OBJECT, forced moves/acks) | working | docs/protocol/movement.md. Monster move decoded from the client (spline, packed offsets); our MSG_MOVE stream (`ow::client::MovementSender`) matches the original client's packet for packet and the server relays it (T-0058). Swimming (T-0125): the liquid height query, the swim state machine, START/STOP_SWIM and the pitch packets, verified live. Air momentum (T-0060); flying and the swim speeds/ascend packets match the original's, the mouse-steer cadence too (T-0203); transports to do |
| `owbot` headless client: logs in, enters world, prints events | basic | answers time sync; tracks objects (`-q` summary) |
| Warden (module download, RC4, check responses) | — | required eventually; until then disable it on the test server while testing |

## M3: Rendering

| Component | Status | Notes |
|---|---|---|
| Window plus Vulkan device, swapchain, frame pacing | basic | `openwow` app: SDL3 + Vulkan 1.3 (Vulkan-Hpp RAII, VMA), test triangle, screenshot readback; frame pacing like the original (maxFPS 200, maxFPSBk 30 in the background, which keeps running when the compositor hides the window; T-0254, docs/re/frame-rate.md) |
| Shaders and material system | — | |
| WDT/ADT terrain (MCNK, texture layers, alpha maps, holes, shadows) | basic | `openwow --map Azeroth --pos X Y Z`; tiles stream around the camera (loader thread + prefetch), frustum culling per chunk/group/instance; textures and models are never evicted yet; docs/formats/adt.md |
| Liquids (MH2O, MCLQ, WMO liquids) | working | ADT MH2O and WMO MLIQ water/ocean/magma/slime with animated textures and zone-light colours; water colour model from the client's shaders and procedural depth ramps (T-0098); MLIQ cells cut by portals as the client does (T-0221); CMaterialMagma (scrolling, unlit, vertex colour) and interior WMO liquid with its material colour, MCLQ layers (all of Outland and old instances) (T-0121); docs/re/liquids.md |
| WMO (groups, portals, batches, vertex colours, doodad sets) | basic | groups, batches, MOCV interior lighting, blend modes, doodad sets, MLIQ; MFOG interior fog as the client blends it (T-0051); the client's camera group lookup and portal visibility, with doodads (MODR) and liquids shown with their groups (T-0221); outdoor scene not yet clipped to the way-out rectangles, no interior light, no underwater WMO fog; docs/formats/wmo.md |
| M2 static then animated (bones, skins, texture animations) | basic | doodads play Stand: GPU skinning, billboards, colour/transparency/uv tracks, .anim files (T-0037); replaceable textures (T-0038); unit animation state (T-0054); stand states - sit, sleep, kneel, chairs - from UNIT_FIELD_BYTES_1 as the client does (T-0166, docs/re/stand-state.md); docs/formats/m2.md |
| Character/creature appearance (skins, hair, geosets, NPC bakes) | wip | CharSections compositing, hair/facial geosets, creature texture variations, baked NPC skins (T-0038); player equipment: item textures, geosets, cape, helm/shoulder/weapon models on attachment points, helm hides hair (T-0056); not yet: sheathed weapons, NPC items; docs/re/character.md |
| Player (movement, ground following, third-person camera, unit animation) | wip | `openwow --player` offline, `openwow --login` online (T-0058): run/walk/backwards/strafe/jump/fall with matching animations; unit collision as the client's CMovement (T-0057, docs/re/collision.md): walls, 50 degree slopes, step-up, sliding, ceilings, camera pulled in front of walls; server speeds, root, teleports and map changes; swimming with the surface from the ADT/WMO liquid data (T-0125: wade, float, dive, the swim animations and packets), flying with `.gm fly` (T-0203; animations and the surface jump-out: T-0318) |
| Particles, ribbons | basic | particle emitters simulated and drawn, verified vs the original (T-0055, d81875c); ribbons parsed (T-0107 tracks ribbon draw and remaining particle flags); docs/re/particles.md |
| Sky, light, fog (Light*.dbc, LightParams, skyboxes) | basic | zone lights plus day keyframes, sky gradient, sun disc; sun path approximated; `--time HH:MM`; docs/re/lighting.md |
| Ground effects (detail doodads) | partial | client generator + RNG reimplemented, instanced draw (docs/re/detail-doodads.md); per-instance match not yet hook-verified |
| Weather, shadows, projected textures | — | |
| WDL far terrain, minimap | — | |

## M4: UI engine

| Component | Status | Notes |
|---|---|---|
| Lua 5.1 (WoW-patched) | basic | Lua 5.1.5 vendored (`third_party/lua51`); WoW's additions in `ow_*.c`: the `bit` library, `strsplit`/`strtrim`/`strjoin`/`strreplace`/`strconcat`/`strlenutf8`, `table.wipe` and the whole taint surface (`issecure`, `issecurevariable`, `forceinsecure`, `securecall`, `hooksecurefunc`) with the VM's per-value taint behind it, all unit-tested against behaviour observed in the running client. The one knowing divergence (a bare constant written in a tainted context) is recorded. The Lua 5.0 table names (`getn`, `foreach`, …) the client still carries are T-0084. `docs/re/lua.md` |
| FrameXML/GlueXML loader, templates, inheritance, virtual frames | basic | `ow::ui` (T-0041): TOC, Expat XML, templates/inherits/`$parent`/ScrollChild, the client's load log. GlueXML's log is byte-identical to the original's (683 lines, 580 frames), and so is FrameXML.toc's block (T-0325). `owtool ui load`, docs/re/ui.md |
| Widget types (Frame, Button, Texture, FontString, EditBox, ScrollFrame, Slider, StatusBar, Model …) | basic | drawn from GlueXML by `openwow --glue` (T-0218): textures (coordinates, colours, ADD, tiling), font strings, backdrops, button and check button states, edit boxes' own regions; edit boxes take the focus, typed text, editing keys and show it (password stars, a cursor; T-0243). Model frames draw their M2 scene through the model's camera (T-0242; colours wait on T-0298/T-0299). No SimpleHTML (T-0244) or edit box selection yet |
| Layout engine (anchors, scale, strata/levels), input routing | basic | anchors, sizes, scale and the client's edge rules (T-0114), strata, levels and the draw order (T-0218): 2045 of 2242 GlueXML objects match the original's GetLeft/GetBottom/GetWidth/GetHeight, all 933 shared frames its strata/level/visibility, 918 their regions (docs/re/ui.md "Layout", "Drawing"); input routing (`ow::ui::InputRouter`, T-0243): the mouse's frame by strata/level with hit rect insets, OnEnter/OnLeave, clicks, keyboard frames, OnUpdate (docs/re/ui.md "Input"); no clamping, dragging or moving yet. In the world (T-0326): FrameXML drawn over the scene with UIParent at the client's scale (0.9 above 853 px high), and the input goes to the frames first, the world gets the rest (docs/re/ui.md "The world's input"); `--interim-hud` draws the old HUD instead |
| Fonts (FreeType, outlines, shadows) | basic | `<Font>` objects, inheritance and the client's warnings, SetFont/SetFontObject; `ow::ui::FontMeasure` measures text as the client's font engine does (whole pixels, unhinted, advance+1, negative kerning, wrapping) and matches every measured GlueXML FontString (T-0217, docs/re/ui.md "Fonts"); drawing comes with T-0218 |
| Glue screens: login, realm list, character select/create | basic | **Interim native stand-in (T-0117)**, not GlueXML: `ow::ui::Draw2d`/`Font`/`TextField` (one 2D pipeline, FreeType glyph atlas) plus `ow::app::FrontEnd` — login → realm list → character list → world, keyboard/mouse, `--ui-step` for automation. The GlueXML login screen draws with `--glue` (T-0218) over its Northrend background model (T-0242); it takes the mouse and keyboard and logs in to the character screen (T-0243), which lists nothing yet. Character select shows the selected character's model (T-0119), without the race's glue background. docs/re/ui.md |
| Lua API: glue | — | |
| Lua API: in-game (~2000 functions) and events | partial | T-0325: ~370 functions answering for an empty world (no player object, group, queue), 82 click-only actions logged as not wired, the client's CVars with defaults, `string.format`'s positional args, LoadAddOn; VARIABLES_LOADED/PLAYER_LOGIN/PLAYER_ENTERING_WORLD in the client's order (`Interface::enterWorld`). The unit API from the objects (T-0327): the client's unit tokens, ~30 Unit* functions, the field events of the watched units (UNIT_HEALTH, UNIT_MANA, ...), PLAYER_TARGET_CHANGED, UNIT_NAME_UPDATE; PlayerFrame/TargetFrame show names, health, power, levels live; status bars fill and colour. LootFrame (T-0331): the client's loot window, its Lua API and events, auto-loot, right-click loot in the world. Bags and equipment (T-0332): the container/inventory/cursor API from the objects, moving and equipping items, BAG_UPDATE and friends, CharacterFrame with its slots; not yet its model, stats, GetItemInfo, item use. Action bars, spellbook and casting bar (T-0328): the action/spell Lua API, ACTIONBAR_*/SPELL_*/UNIT_SPELLCAST_* events, the action keys through Bindings.xml, Cooldown sweeps; verified live (key 2 casts Fireball, the casting bar and the GCD sweep show). Chat (T-0329): ChatFrame1 shows the CHAT_MSG_* events with the client's thirteen arguments, the chat windows' and colours' defaults, SendChatMessage, the channel table and API, ScrollingMessageFrame; say/whisper/channel in and out verified live against the original. Quests (T-0335): QuestFrame, QuestLogFrame, WatchFrame (docs/re/quests.md). Gossip (T-0334): GossipFrame from the client's GossipInfo state (menus, the npccache text by sex and probability, `$` codes, options and quests, confirm/code/select, the closes and the reach check), right-click to talk; checked live against the original at Innkeeper Farley (docs/re/gossip.md). GameTooltip (T-0333): FrameXML tooltip layout, dynamic TextLeftN/TextRightN FontStrings, SetOwner/anchors, SetSpell/SetSpellByID, spell description token expansion, SetAction, SetHyperlink, SetInventoryItem, SetBagItem, SetLootItem, SetUnit; verified against original client tooltip dumps. Left: animation groups (T-0337), portraits, auras, UnitSelectionColor (T-0343..T-0346). docs/re/ui.md "The in-game API", "Units", docs/re/tooltip.md |
| Addon loading, SavedVariables, taint/secure templates | partial | LoadAddOn loads the archives' Blizzard add-ons (T-0325; no dependency/version checks, no SavedVariables yet); the VM's per-value taint (`TValue + 0xC`) and the five taint functions are implemented (T-0083, `docs/re/lua.md`); what is left for addon loading is the FrameXML/addon loader that *consumes* them (T-0041); the client's own `compat.lua` shim (`str.*`, global `wipe`, `mod`) is already known and documented there |

## M5: World and gameplay

| Component | Status | Notes |
|---|---|---|
| Object manager, units, players, gameobjects, items, containers | wip | `ow::object` (fields plus movement); `openwow --login` draws every unit and player (creature display ids, player appearance bytes, death pose) and M2 gameobjects (GameObjectDisplayInfo, packed rotation, state animations; T-0059). Transports (moving WMOs) to do. Our own death, the corpse, the ghost at the graveyard and being brought back are in (T-0075, docs/protocol/death.md), verified live. Targeting as the client's (click, Tab's cone and cycle, faction-template reactions, `CMSG_SET_SELECTION`) and the name/creature queries, shown by an interim HUD - our frame, the target's, a selection ring, unit names (T-0122, docs/re/targeting.md); reputation/forced reactions and duel/group PvP rules not yet |
| Movement (local plus remote interpolation, splines, transports) | wip | remote units follow monster splines and dead-reckon from MSG_MOVE flags and speeds (T-0058); transport motion as the client computes it - ship and zeppelin paths on the client's catmull-rom spline, elevator keyframes - in `ow::world` and checked against the server's create blocks (T-0355, docs/re/transports.md); drawing transports, riding them and vehicles to do |
| Collision (terrain/WMO/M2), camera, click-to-move | wip | unit movement collision and the client's camera collision with its frustum pull-in and water (T-0057, T-0080, T-0214, T-0215; checked against the original on a Northshire run, T-0079, and the camera on terrain, T-0214; docs/re/collision.md, docs/re/camera.md) and swimming without gravity (T-0125), with the breath/fatigue bars (T-0158, docs/protocol/mirror-timer.md); flying through the swim sweep (T-0203); not yet: the client's camera collision, transports, click-to-move |
| Character models: customisation, equipment, mounts | — | |
| Spells: casting, auras, cooldowns, visuals (SpellVisualKit) | wip | every spell opcode read as the client reads it (start/go/failures, cooldowns, initial spells, action bar, spell and periodic damage, auras; docs/protocol/spell.md), the number keys cast the first action bar at the right target with the client's own refusal messages, cast bars, the global cooldown, auras on us and on the target, and the visuals: precast/cast/impact kits on their M2 attachment points, the missile, the cast animations (T-0126, docs/re/spell-visuals.md). Verified live: a mage's Fireball on a kobold. The bar and the auras show the spells' icons (T-0148). Sounds, procs, area/state/channel kits, missile arcs, the client's full target resolution and category cooldowns are to do |
| Combat, combat log, threat display | wip | melee only: `CMSG_ATTACKSWING`/`CMSG_ATTACKSTOP`, `SMSG_ATTACKSTART`/`STOP`/`ATTACKERSTATEUPDATE` and the four swing refusals (all verified against a live server - kills, xp and level ups agree), the attack animations of both sides on the attacker's own clock, walking to a target that is out of reach, and the interim HUD's right-button auto-attack with floating damage text (T-0123, docs/protocol/combat.md). Spell damage and periodic ticks float too (T-0126), as do environment damage and power gains; power ticks, xp, discoveries, pushed items and enchantments are parsed and kept for the UI (T-0186, docs/protocol/logs.md). Ranged, threat, the combat log and the client's own CombatText are to do |
| Chat, channels, social, guild, groups/raids | wip | say, yell, whisper (both directions verified live), the server's system lines and GM chat, `SMSG_NOTIFICATION`, the three chat notices (a refused whisper now says so), channel join/leave/list and the channel notices, `.` and `/` commands from the interim chat box, `owbot --say/--whisper` (T-0124, docs/protocol/chat.md). ChatFrame1 from FrameXML with the client's events and channel table (T-0329, docs/re/chat-frame.md). To do: joining the zone channels on entering a zone, guild, groups/raids, social, text emotes, AFK/DND, add-on messages |
| Quests, gossip, vendors, trainers, mail, auction house, bank | wip | gossip: menus, NPC texts, options, quest lists and their packets (T-0334, docs/protocol/gossip.md, docs/re/gossip.md); quests (T-0335): the quest dialog (greeting, details, progress, rewards, accept/decline/complete/choose), the questcache, the quest log from the player's fields with headers, collapse, objectives and watches, the progress messages, QuestFrame/QuestLogFrame/WatchFrame through their Lua API; taken, killed for and handed in live at Northshire (docs/protocol/quests.md, docs/re/quests.md). Not yet: quest sharing, POIs, the log's reward XP formula, reputation objectives. Vendors and trainers (T-0336): MerchantFrame (the goods, buying, selling from the bags, buyback, the repair cursor and Repair All with the client's cost) and the trainer state Blizzard_TrainerUI reads (groups, filters, order, the state refresh after a learn), SMSG_LEARNED/SUPERCEDED/REMOVED_SPELL into the spellbook; bought, sold, bought back, repaired and learned live at Northshire (docs/protocol/merchant.md, docs/re/merchant.md). Not yet: refunds, a vendor's item on the cursor, guild repairs, the original-client comparison |
| Interacting with units and objects; loot | wip | the right-click decision as the client makes it (loot, skin, gossip, quest giver, other NPCs, attack; `ow::client::unitInteraction`), `CMSG_LOOT` / `GOSSIP_HELLO` / `QUESTGIVER_HELLO` / `GAMEOBJ_USE`, every loot packet parsed and the loot window kept by `Session` (money, items, slot types, release); verified live with `owbot --loot` (an item reaches the backpack fields; T-0330, docs/protocol/loot.md). Right-click on an NPC targets it and says hello within its reach + 4 yards (T-0334). The LootFrame UI (T-0331), group rolls and SMSG_LOOT_LIST (T-0338), walking into range and skinning (T-0339) to do |
| LFG, battlegrounds, arenas, calendar, achievements | — | |
| Vehicles, phasing, cinematics/movies | — | |

## M6: Audio and polish

| Component | Status | Notes |
|---|---|---|
| Sound kits, music, ambience, zone music, 3D sound | — | |
| Options, keybindings, macros | partial | Bindings (T-0341): Bindings.xml and DefaultBindings.wtf drive the action, chat and movement keys and Escape (TOGGLEGAMEMENU); a modified key falls back to fewer modifiers as the client does; the movement functions set the input control the player reads (docs/re/bindings.md). Left: SetBinding/SaveBindings, the key bindings frame, targeting and camera bindings, mouse-button bindings, macros. |
| Performance parity measurements | — | `docs/perf.md` |
