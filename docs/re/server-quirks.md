# AzerothCore quirks (client-visible)

Places where the local AzerothCore server behaves differently from what the original client expects.
openwow must follow the **original client**. Don't fix these by changing the server; document them here.

| Area | Quirk | Evidence | Impact on openwow |
|---|---|---|---|
| Disconnect | A dropped connection doesn't log the character out: `WorldSessionMgr` parks the session as an "offline session" (`HandleSocketClosed`, the "pussywizard" anti combat-log change) and the character stays in the world, `characters.online = 1`, until it is cleaned up later; a new login attaches to it. | `src/server/game/Server/WorldSessionMgr.cpp` ~l.135; seen 2026-10-13 (T-0058): Owtwo still in the world minutes after openwow exited | `openwow` sends `CMSG_LOGOUT_REQUEST` on exit like the original, but outside rest areas the logout is a 20 s countdown it doesn't wait for. Don't read `online = 1` as "our client is still connected". |
| Falling | Movement isn't validated: a client falling through the world to z = -140 was accepted, then killed by the void (character dead on the next login). | T-0058, before the PlayerController terrain guard | Our movement must be right; the server won't catch mistakes. Revive with `revive <name>` on the console. |
| Jump fields | `MovementInfo::JumpInfo` names the two direction floats `sinAngle, cosAngle`; on the wire cos comes first. Harmless (it relays them unchanged). | docs/protocol/movement.md | Read cos then sin. |
| Re-login during logout | Logging in again while the previous session's logout countdown is still running (e.g. right after a client sent `CMSG_LOGOUT_REQUEST` and disconnected outside a rest area) gave `SMSG_LOGIN_VERIFY_WORLD` with position **(0, 0, 0)** on the right map; after the server finished the logout (`characters.online = 0`) the same login read the real position. | T-0065, 2026-10-13: owbot logout then `openwow --login` 7 s later | The client then starts at the map origin and sends moves from there, which the server accepts. Tests: wait for `online = 0` between logins of the same character. Client side: don't trust an all-zero verify position (T-0073). |
