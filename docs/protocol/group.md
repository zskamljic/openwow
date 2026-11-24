# Parties (SMSG_GROUP_LIST 0x7D, T-0467)

The original's four-slot party table and the reaction refresh it does when the table changes. The raid
branch (`flags & 0x01`, `0x006D8FF8`) uses a separate 40-slot table at `0x00BEB608`; it is deliberately not
modelled here. Every address below was decompiled from `Wow.exe` 12340; the packet bytes were checked against
`captures/2026-11-18-160607.owpk` and a live two-client party on the local AzerothCore server.

## Wire layouts

`SMSG_GROUP_LIST` (`0x006D8870`):

| Field | Type | Notes |
|---|---|---|
| flags | u8 | bit 0x01 = raid; bit 0x08 = LFG fields present. The decompiler's `0x800` is this wire bit shifted left by 8 (`0x006D887D`). |
| subgroup, member flags, role | u8 × 3 | our own values from the header, kept at `0x00BD1988..8A` |
| LFG byte, LFG data | u8, u32 | only when `flags & 0x08` |
| groupGuid | u64 | |
| counter | u32 | same guid + counter within 60 s is dropped (`0x006D8870`) |
| count | u32 | bounded by the raid table's `0x28` at `0x006D8E70` |
| members | count × `(CString name, u64 guid, u8 status, u8 subgroup, u8 flags, u8 role)` | `status` is the whole byte: `online()` is `status != 0`, not a bit test |
| leaderGuid | u64 | |
| lootMethod, lootMaster, lootThreshold | u8, u64, u8 | present only when `count != 0` |
| three more bytes | u8 × 3 | copied by the client, not printed |

`SMSG_PARTY_COMMAND_RESULT` (`0x006CBEC0`): `u32 operation`, `CString name`, `u32 result`, `u32 extra`.
Result 0 with operation 2 (leave) clears the party and posts `ERR_LEFT_GROUP_YOU`; the other results select a
`GameError_Show` key from the `0x00AC8AF0` table (e.g. 5 `ERR_ALREADY_IN_GROUP_S`, 7 `ERR_NOT_LEADER`, 8
`ERR_PLAYER_WRONG_FACTION`). Those with table entry +4 = 1 go to `UI_INFO_MESSAGE`, +4 = 2 to
`UI_ERROR_MESSAGE`, the rest are chat's `CHAT_MSG_SYSTEM`.

`CMSG_REQUEST_PARTY_MEMBER_STATS` (`0x27F`) is a bare `u64 guid` (`0x0052D484`). `InviteUnit`/`AcceptGroup`
send `CMSG_GROUP_INVITE 0x6E` / `CMSG_GROUP_ACCEPT 0x72` with `u32 flags` from the first three Lua booleans
(`0x0051A6E0`, `0x0051AB20`).

### SMSG_PARTY_MEMBER_STATS 0x07E / _FULL 0x2F2 (T-0516)

Handler `0x006CF9B0`: FULL starts with a u8 (non-zero also passes the guid to `0x0054D100`), then a packed guid and
a u32 mask; each bit adds its field in order: `0x1` u16 status (online 0x1; the mask's top bit sets status 0x20),
`0x2` u32 health, `0x4` u32 max health, `0x8` u8 power type, `0x10` u16 power, `0x20` u16 max power, `0x40` u16
level, `0x80` u16 zone (AreaTable id), `0x100` i16 x, i16 y, `0x200` auras (u64 mask, per set bit u32 spell + u8
flags), `0x400` u64 pet guid, `0x800` pet name (CString, at most 0x50), `0x1000` u16 pet model, `0x2000`/`0x4000` u32
pet health/max, `0x8000` u8 pet power type, `0x10000`/`0x20000` u16 pet power/max, `0x40000` pet auras, `0x80000`
u32. The member's 0x310-byte record (`0x00513C30`) is copied (FULL: zeroed), overwritten, and stored back only for a
guid in the group. The aura mask's pairs overwrite all 64 slots of the member record, not just the set ones.
Ours: `net::parsePartyMemberStats` (up to position and the aura pair), `Session::partyMemberStats`; the pet
fields (0x400 and up) and 0x80000 are still not read. The record's auras answer `UnitAura` for an out-of-sight
member (0x006147C0, T-0367; docs/re/unit-auras.md).

## What the handler does

1. `0x0052D6E0(0)` clears all four slots (`0x00BD1948` guids, `0x00BD0D00` stats, `0x00BD0CD0` names), and
   calls `CGUnit_C_OnReactionChanged` (`0x0071F8F0`) on every member with an object **and on our player even
   when there are no members**. That player refresh is the first `CMSG_QUESTGIVER_STATUS_MULTIPLE_QUERY 0x417`
   in the capture.
2. `0x0052D410` fills a free slot per member. With no object and no saved stats it sends `0x27F`; with an
   object it refreshes the member's reaction at `0x0052D501`. While the old member count (`0x00BD1998`) is 0,
   it also refreshes **our player** after the object branch, so the first list of a party sends a second `0x417`
   even for a member it had to ask about (`0x0052D5E7`). An offline member's target is cleared at `0x0052D514`.
3. The first list of a party sends `MSG_RAID_TARGET_UPDATE 0x321` with one byte `0xFF` (clear all icons) at
   `0x006D8D42`, after the member and player refreshes. A later list does not.
4. `0x0052BC80` sets leader (event `0xB6 PARTY_LEADER_CHANGED`), `0x0052BD90` sets loot (event
   `0xB9 PARTY_LOOT_METHOD_CHANGED`), `0x00615020` signals `0xB5 PARTY_MEMBERS_CHANGED`, then roles signal
   `0x207 PLAYER_ROLES_ASSIGNED`. Members lost from the old list have their targets cleared (`0x006D8D50`).
   Leaving (`0x7F`, operation 2, result 0) calls `0x0052D6E0(1)`, which signals the events itself.

This is why the reference capture's first `0x7D` is followed by `0x417`, `0x27F`, `0x417`, `0x321` and a later
one by a single `0x417`. An in-view member skips the `0x27F` and may add its own `0x417`, so the counts are
checked against the branch that actually ran, not a hardcoded total.

## Lua surface

`GetNumPartyMembers` / `GetPartyMember` / `IsPartyLeader` / `GetPartyLeaderIndex` / `UnitInParty` /
`UnitIsPartyLeader` / `UnitGroupRolesAssigned` / `GetLootMethod` / `GetLootThreshold` read this table.
`Script_UnitTokenByName` (`0x0060A630`) matches a **name** against the player, then `partyN` names from the
party frame, then pet names; so `UnitInParty("Name")` works without an object for that player. It pushes `1`
or `nil`, as `0x0060C920` does.

## Live check

Create two fresh characters on *different* accounts (one character per account may be online at a time), then
run two headless clients with deterministic scripts:

```sh
 gamescope --backend headless -W 800 -H 600 -- env OPENWOW_CLIENT_DIR=/mnt/big_media/Downloads/WarmaneLocal \
   build/debug/src/app/openwow -v --size 800x600 --capture /tmp/group-B.owpk \
   --script-string 'login("owtest","owtest","Owgrpb") sleep(6) ui([[ ... event handler ... ]]) sleep(10) ui([[AcceptGroup()]]) sleep(20) quit()'
sleep 2
 gamescope --backend headless -W 800 -H 600 -- env OPENWOW_CLIENT_DIR=/mnt/big_media/Downloads/WarmaneLocal \
   build/debug/src/app/openwow -v --size 800x600 --capture /tmp/group-A.owpk \
   --script-string 'login("openwow","openwow","Owgrpa") sleep(6) ui([[ ... event handler ... ]]) ui([[InviteUnit("Owgrpb")]]) sleep(32) quit()'
build/debug/src/tools/owtool/owtool pkt dump /tmp/group-A.owpk
```

T-0467 used `Owgrpa` (`openwow`) and `Owgrpb` (`owtest`); the captures are `/tmp/opencode/t0467-live6-*.owpk`.
`LeaveParty()` is a Lua stub in this client (`src/ui/src/game_api.cpp`) and sends nothing, so a stale group
cannot be cleared that way — always use characters that are free at the start.
