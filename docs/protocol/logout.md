# Logging out and quitting

How the 3.3.5a client (build 12340) leaves the world, read out of `Wow.exe` (T-0476). Our code:
`ow::client::Session` (`requestLogout`, `forceLogout`, `cancelLogout`, the three handlers, `leaveWorld`), the
game API's Lua functions (`src/ui/src/game_api.cpp`), `GameUi::fireWorldEvents` and the main loop's return to the
character screen (`src/app/main.cpp`).

## The Lua functions

| Lua | Address | Does |
|---|---|---|
| `Logout()` | `0x00510430` | `ClientServices::Logout(quit 0, force 0)` |
| `Quit()` | `0x00510450` | `ClientServices::Logout(quit 1, force 0)` |
| `ForceLogout()` | `0x005109F0` | `0x006B21F0` -> `ClientServices::Logout(0, 1)` |
| `ForceQuit()` | `0x00510A00` | `0x004033C0(0)`: the client closes; nothing is sent |
| `CancelLogout()` | `0x0051AC90` | `0x006B18C0`; from tainted code a blocked action instead (`Script_SignalBlockedAction`, not modelled) |

`ClientServices::Logout` (`0x006B1930`) keeps two bytes: **+0x2F58** "quit" and **+0x2F59** "a request is
pending". Unless forced, it does nothing while a request is pending; otherwise it stores the quit flag, sends
`CMSG_LOGOUT_REQUEST` (0x4B) and marks the request pending. Forced, it sends `CMSG_PLAYER_LOGOUT` (0x4A) and marks
nothing. `0x006B18C0` (CancelLogout) sends `CMSG_LOGOUT_CANCEL` (0x4E) and clears the pending byte.

## The server's answers

- **`SMSG_LOGOUT_RESPONSE`** (`u32 result, u8 instant`; `0x006B08B0`): result != 0 is GameError 0x19A,
  `ERR_LOGOUT_FAILED` ("You can't logout now.", kind 2: `UI_ERROR_MESSAGE`), and the request is no longer pending.
  Result 0 without `instant`: event 0x103 + quit, `PLAYER_CAMPING` or `PLAYER_QUITING` (FrameXML shows the CAMP /
  QUIT popup with its 20 s countdown). Instant: nothing; `SMSG_LOGOUT_COMPLETE` follows. Either way the request
  stays pending.
- **`SMSG_LOGOUT_CANCEL_ACK`** (empty; `0x006B0900`): event 0x105, `LOGOUT_CANCEL`, only while a request is
  pending - so after CancelLogout(), which cleared it, the ack raises nothing; a server-side cancel does.
- **`SMSG_LOGOUT_COMPLETE`** (empty; `0x006B2180`): in the world, `0x006B1840` leaves it and raises `LOGOUT_CANCEL`
  if a request is still pending (it is after a normal logout: that closes the popup); `0x00406510(1, 1, 0)` clears
  every world subsystem and opens the glue screen `"charselect"` on the same connection; then, with the quit byte
  set, `0x004033C0(0)` closes the client.

The client itself never cancels a logout because the player moved: the server does (and answers with the ack).
Event names checked in the event table (`0x00C24EB0`: 0x103 `PLAYER_CAMPING`, 0x104 `PLAYER_QUITING`, 0x105
`LOGOUT_CANCEL`); the error in GameError's table (`0x00AC8AF0` + 0x19A x 0x14).

## openwow

`Session` keeps the two bytes (`m_logoutQuit`, `m_logoutPending`) and queues the events
(`takeLogoutEvents`) for `GameUi`; `takeLogoutComplete` tells the main loop, which drops the world UI and, unless
quitting, opens the glue character screen with `Session::leaveWorld()`'s fresh Session on the same connection
(our world state lives in the Session, so a new one stands for the client's 0x00406510).

**Checked live** (2026-11-18, AzerothCore). Owshield on the GM account `openwow`: `Logout()` -> instant response ->
the character screen listing the account's characters; `EnterWorld()` from there back into the world with
FrameXML; jumping, `Logout()` -> result 3 -> `UI_ERROR_MESSAGE` "You can't logout now."; `Quit()` -> the client
closes after the completion; `ForceQuit()` closes at once. GM accounts always log out instantly (the RBAC
instant-logout permission), so the countdown was checked with Owplain on the plain account `owplain`:
`Logout()` -> result 0, not instant -> `PLAYER_CAMPING` and the CAMP popup counting down; its Cancel button sends
`CMSG_LOGOUT_CANCEL` twice (the button and the popup's OnHide both call `CancelLogout()`), the two acks raise no
`LOGOUT_CANCEL` and the popup is gone; a `Logout()` while one is pending sends nothing; holding forward during the
countdown does not move the character (the server roots it) and does not cancel it; after 20 s
`SMSG_LOGOUT_COMPLETE` -> `LOGOUT_CANCEL` (the request was still pending) -> the character screen. `ForceLogout()`
sends what the client sends, which AzerothCore ignores (docs/re/server-quirks.md). The popup's text shows the
client's `|4Second:Seconds;` escape raw: our FontStrings do not resolve it yet (T-0488).
