# Lua API (original client)

Blizzard registers Lua C functions from static `{ const char* name; lua_CFunction fn; }` tables.
Known table locations (bounds not yet determined; full extraction is T-0005):

| Table | Example entry | Notes |
|---|---|---|
| glue | `0x00AC3F10` `DefaultServerLogin` → `0x004DC260`, `0x00AC4168` `RunScript` → `0x004DD490` | GlueXML API |
| game | `0x00AC8578` `RunScript` → `0x00510B30` | in-game API (one of several tables) |

`FrameScript_Execute(code, chunkName, taint)` @ `0x00819210` runs a Lua string on the UI state
(`0x00D3F78C`). The hook's command channel uses it (docs/re/hook.md).
