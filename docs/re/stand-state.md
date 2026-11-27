# Stand states: sitting, sleeping, kneeling

A unit's stand state is byte 0 of `UNIT_FIELD_BYTES_1` (0 stand, 1 sit, 2 sit on a chair, 3 sleep,
4/5/6 low/medium/high chair, 7 dead, 8 kneel, 9 submerged). Only the server changes it; the client
asks with `CMSG_STANDSTATECHANGE` and draws whatever the field says. Read out of Wow.exe build 12340
for T-0166.

## Asking for a change

`CGPlayer_C_RequestStandState` @ `0x006DCB40` sends `CMSG_STANDSTATECHANGE` (0x101) with the state as a
**u32** (`PutUInt32(0x101)`, `PutUInt32(state)`), then calls `CGUnit_C_OnStandStateChanged` (which
does not change the field). It refuses, silently:

| Check | Where |
|---|---|
| not the active player | the guid at `self+8` against `FUN_004D3790` |
| dead | `UNIT_FIELD_HEALTH` (descriptor `+0x48`) < 1 |
| on a flight path | `UNIT_FIELD_FLAGS` bit 0x100000 |
| feigning death | `UNIT_FIELD_FLAGS_2` bit 1 |
| channelling a spell that is not castable while sitting | `UNIT_CHANNEL_SPELL` set and its `Attributes & 0x8000000` clear |
| any state but 0 while moving, falling, swimming or flying | movement flags `& 0x2E0100F` |
| sitting (1) or sleeping (3) while turning | movement flags `& 0x30` |
| four not understood | `+0x9C0` (the mount display, T-0297, below)/`+0xA30`, `FUN_0056C220`, `+0xA38 & 0x400`, `+0xA60`, `FUN_00714AC0` |

Who asks:

- the **X key** (`Script_SitStandOrDescendStart` @ `0x0051B1D0`): sit when standing, otherwise stand;
  while flying (movement flag 0x2000000) the key descends instead;
- **starting to move** (`0x00727400`), when the state is not 0: stand;
- **a melee swing** (`ClientServices_SendAttackSwing` @ `0x006E2610`): stand before sending it;
- **casting**, through the `autoStand` CVar (`0x00731260` -> `FUN_0071B090`): stand, or refuse with
  error 0x8E when autoStand is off (the NOT_STANDING check is in docs/re/spell-rules.md);
- waking from sleep on some movement (`0x0072D3F0`, `0x0072D470`, `0x0072EA50`: state 3 only).

`SMSG_STANDSTATE_UPDATE` (0x29D, `0x0073F540`) carries one byte and only re-runs
`CGUnit_C_OnStandStateChanged` on the active player; the field update is what changes the state.

## The animation

`CGUnit_C_OnStandStateChanged` @ `0x0073F060` sets bit 0x40 in `CGUnit_C+0xA38` and re-chooses the
unit's animation (`CGUnit_C_RefreshAnimation` 0x0073AC30 -> `CGUnit_C_ChooseAnimation` 0x00724500).
The chooser tries its sources in priority order; the stand state is one of the late ones
(`0x0071E1F0`), so moving, swimming, spells and swings come first. It switches on the current state
with the **previous** one (`CGUnit_C+0x9F8`, set to the current state right after the choice):

| State | Previous | AnimationData id |
|---|---|---|
| 0 stand | 1 | 98 SitGroundUp (one-shot) |
| 0 stand | 3 | 101 SleepUp (one-shot) |
| 0 stand | 8 | 116 KneelEnd (one-shot) |
| 0 stand | other | none: the ordinary stand |
| 1 sit | 0 (or still playing 96) | 96 SitGroundDown (one-shot) |
| 1 sit | other | 97 SitGround |
| 3 sleep | 0 | 99 SleepDown (one-shot) |
| 3 sleep | other | 100 Sleep |
| 4 / 5 / 6 | any | 102 SitChairLow / 103 SitChairMed / 104 SitChairHigh |
| 8 kneel | 0 | 114 KneelStart (one-shot) |
| 8 kneel | other | 115 KneelLoop |
| 7 dead | | 6 Dead, or 472 / 132 (drowned) - we draw death from the health |
| 2, 9 | | none |

Because the previous state is updated as soon as the transition is chosen, the one-shot plays to its
end and the next choice (when it ends) gives the held animation. A change while the unit is busy
(running) is remembered without its transition.

Ours: `ow::world::standAnimation` (the table) and `ow::world::StandAnimator` (the previous state and
the one-shot), used by `PlayerController` for us and `ObjectPresenter` for everyone else;
`ow::client::Session::requestStandState`; the X key and `--sit-after S` in the app.

## The dismount gate `CGUnit_C +0x9C0` (T-0297)

It is the unit's **cached `UNIT_FIELD_MOUNTDISPLAYID`** (the mount display id), not a vehicle seat. Decompiled
writers and readers in build 12340:

| Address | Role |
|---|---|
| `CGUnit_C_SetMountDisplay 0x00740450` | the writer: `unit[0x270] = display` (`+0x9C0`); acts only on a change; `0` removes the mount (`0x0073D940`) and a new value builds it (`0x0073D5D0`). |
| `CGUnit_C_OnMountDisplayChanged 0x007419C0` | `UNIT_FIELD_MOUNTDISPLAYID`'s callback (descriptor byte `0xFC` at `unit+0xD0`), calls `0x00740450` with the field's value. Other callers of the setter: `0x007412B0`, `0x007FEC00`, `Spell_C_TurnSpellOff 0x00802F80`. |
| `NetClient_HandleDismount 0x00741A40` | `SMSG_DISMOUNT 0x3AC`; returns unless `+0x9C0 != 0`. |
| `Script_IsMounted 0x006125A0` | answers 1 while `+0x9C0 > 0` and `+0xA30 & 0x10000000 == 0`. |

The handler's exact branch: with a vehicle kit at `unit+0xF5C` (`unit[0x3d7]`) whose `+0x178` is non-zero and has
bit 0 clear, it sets `+0xA30 |= 0x10000000` and returns **without** taking the mount off; otherwise it clears that
bit, calls `CGUnit_C_RemoveMount(1)`, stores `0` in `+0x9C0`, then refreshes the unit (`vtable +0x58`,
`0x007467F0`, `0x007E5130(unit+0x2C)`, `0x00725DF0`). No stand state and no movement flags are touched. This is
the same "dismount held by a vehicle" test as in `0x00740450` (see [mounts.md](mounts.md)), so `SMSG_DISMOUNT`
needs no state beyond the mount-display field our `Session::mountDisplay` already reads. Static decompile only:
no live dismount packet was compared in this task.

Ours (T-0536): `Session::mountDisplay` is a pure query. `Session::onUpdateObject` runs the mount-field callback on
the block's old values before applying the block, clearing `m_localDismount` when our field changes (a create block
starts from 0), as 0x007419C0 only calls the setter 0x00740450 on a change. A change away and back with no query in
between therefore shows the later mount instead of resurrecting the hidden one.
