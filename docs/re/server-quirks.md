# AzerothCore quirks (client-visible)

Places where the local AzerothCore server behaves differently from what the original client expects.
openwow must follow the **original client**. Don't fix these by changing the server; document them here.

| Area | Quirk | Evidence | Impact on openwow |
|---|---|---|---|
| Disconnect | A dropped connection doesn't log the character out: `WorldSessionMgr` parks the session as an "offline session" (`HandleSocketClosed`, the "pussywizard" anti combat-log change) and the character stays in the world, `characters.online = 1`, until it is cleaned up later; a new login attaches to it. | `src/server/game/Server/WorldSessionMgr.cpp` ~l.135; seen 2026-10-13 (T-0058): Owtwo still in the world minutes after openwow exited | `openwow` sends `CMSG_LOGOUT_REQUEST` on exit like the original, but outside rest areas the logout is a 20 s countdown it doesn't wait for. Don't read `online = 1` as "our client is still connected". |
| Falling | Movement isn't validated: a client falling through the world to z = -140 was accepted, then killed by the void (character dead on the next login). | T-0058, before the PlayerController terrain guard | Our movement must be right; the server won't catch mistakes. Revive with `revive <name>` on the console. |
| Jump fields | `MovementInfo::JumpInfo` names the two direction floats `sinAngle, cosAngle`; on the wire cos comes first. Harmless (it relays them unchanged). | docs/protocol/movement.md | Read cos then sin. |
