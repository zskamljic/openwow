# Sound: kits, zone music and ambience (original client)

Implementation: `src/sound/` (`ow::sound`), `src/app/sound_feed.cpp`, `src/ui/src/sound_api.cpp`; tests
`tests/sound_test.cpp`. T-0127. All addresses are from the 12340 binary. T-0150 adds spell kit sounds:
`SpellKitData::soundId` -> `SpellVisuals::playKit` -> `SoundSystem::playGameKit`; see
docs/re/spell-visuals.md "A kit's sound".

## Data

- **SoundEntries.dbc** (row 0x78 bytes): id 0, sound type +4, name +8 (what `PlaySound("name")` finds), ten
  file-name strings +0x0C..+0x30, ten frequency/weight ints +0x34..+0x60, directory +0x5C, volume +0x60,
  flags +0x64 (`0x200`: loop on a channel), min distance +0x68, distance cutoff +0x6C, EAX definition +0x70,
  SoundEntriesAdvanced id +0x74. The runtime kit (0x004CC180) keeps the paths at +4, the volume at +? and the
  shuffle bag at +0x70; how exactly the row's ten files become those paths was *not* decompiled — our loader
  follows the row order and skips empty names.
- **SoundAmbience.dbc** (12 bytes): id 0, day SoundEntries id +4, night +8 (0x004C8C90).
- **ZoneMusic.dbc** (32 bytes): id 0, silence min day +8, min night +0xC, max day +0x10, max night +0x14
  (milliseconds), day SoundEntries id +0x18, night +0x1C (0x004C8D80).
- **ZoneIntroMusicTable.dbc** (20 bytes): id 0, SoundEntries id +8, min delay in minutes +0x10 (0x004C8CF0,
  0x004C9080).
- **AreaTable.dbc**: ambience +0x1C (field 7), zone music +0x20 (field 8), intro +0x24 (field 9); a sub-area
  with 0 falls back to its parent zone's row (0x0078EEB0).
- **WMOAreaTable.dbc**: WMO id +4, nameSet +8, group id +0xC, ambience +0x18 (field 6), zone music +0x1C
  (field 7), intro +0x20 (field 8), area id +0x28 (0x0078E9A0, row lookup 0x00990560). The group row is tried
  first, then group `-1` (the root); outdoors (MOGP flag 0x8 set) the area's row fills what is still 0,
  interior does not. The key is MODF's nameSet and **MOGP +0x38's group id**, not the group's index — our old
  `zoneKey` uses the index; that is a separate bug (T-0127 note). MOHD +0x20 is the WMO id.
- The area id under the player (0x0077FA00) is the map row's AreaTableID (+0x18) when set, else the linked WMO
  row's area, else the terrain chunk's (MCNK +0x34). Outside a WMO, 0x0078F020 uses the area/zone rows above.

## Kit playback

- `SoundInterface2_PlaySoundKit` 0x004C6A40 checks `Sound_EnableAllSound`, then the category's switch, takes a
  file from the kit's bag and plays it. Categories are the table at 0x009F2010 (stride 0x20): 0 SFX, 1 MUSIC,
  2 AMBIENCE, 3 CINEMATIC, 4 SCRIPTSOUND, 5 SCRIPTMUSIC, 6 RACIALCINEMATIC, 7..17 SFX; per-category voice caps
  live at 0x009F2268.
- File pick 0x004CBAC0 (mode 2, set by 0x004C5990): a shuffle bag whose counts start at each file's weight; a
  random draw by remaining weight, never the file picked last, spends one; an empty bag refills from the weights
  (keeping the last pick out), a second refill lets it back in, a third gives up.
- Volume CVars: `Sound_MasterVolume` 0x004D0E60, `Sound_SFXVolume` 0x004D0E80 ("SFX"),
  `Sound_MusicVolume` 0x004D0EB0 ("MUSIC", "SCRIPTMUSIC"), `Sound_AmbienceVolume` 0x004D0EF0 ("AMBIENCE"),
  all applied on top of the kit's own volume. Defaults registered by our client match: 1.0, 1.0, 0.4, 0.6.
- `SoundInterface2_PlaySound` 0x004C8FC0 plays a kit as SFX on no channel (no handle returned);
  `SoundInterface2_PlayScriptFile` 0x004C9110 plays a path as SCRIPTSOUND (one-shot) or SCRIPTMUSIC (looped,
  and sets 0x00B4AAA4 so zone music holds). `StopMusic` goes through 0x004C8680 (a 0.5 s fade, 0x004C93B0 frees
  the zone hold).

## Zone sounds

- Slot table 0x00B4AAB0: 11 slots of 0x24 bytes. Each slot holds music day +0 / night +4, silence min day +8 /
  night +0xC, silence max day +0x10 / night +0x14, ambience day +0x18 / night +0x1C, provider +0x20.
  Writers: slot 0 the area (0x0078EEB0, intro slot 5 via 0x004C8CF0), 1 WorldStateZoneSounds (0x004CBE70),
  2 WorldChunkSounds by map/tile/chunk key (0x004C68E0 / 0x004CCA30, intro slot 7), 10 the screen effect
  (0x004C8FA0 from CGWorldFrame_SetScreenEffect 0x004F7020).
- Day/night index 0x00AC3878 (0 day, 1 night) is set by the zone tick 0x004C9910 from 0x004C9850: day when the
  game time is in [5:30, 21:00). The tick is registered as event 6 at 0x004C9BD0; leaving the world calls
  0x004C9BF0.
- Choice: ambience 0x004C86F0 takes the highest slot whose day/night id is >= 0; when it differs from the
  playing sound the client plays type 2 AMBIENCE, looped, fading in over 5.0 s (0 if 0x00B4AA9C) and the old
  sound out over 5.0 s. Music 0x004C88B0 takes the highest slot with music >= 0; slots 0..2 wait until
  0x00B4AAA0 (now, ms) unless `Sound_ZoneMusicNoDelay`, returning -0x457 ("not yet"). It plays when the sound
  differs: type 1 MUSIC, fade in 0.01 s if nothing plays else 4.0 s, old out over 4.0 s; not while 0x00B4AAA4
  (script music) or a cinematic holds it. A music track ending (0x004C8AB0) leaves silence for
  silenceMin + random(silenceMax − silenceMin) when the same music is still chosen, else 0; an intro may not
  replay for its delay (0x004C9080). Music and ambience each have two channels (0x004C7140, current +0x38 /
  other +0x3C) swapped for the crossfade.
- Area sounds are sampled every tenth frame (0x006D7BB0 -> 0x0078F020). In Elwynn Forest (12) and Goldshire
  (87) the ambience is 35 and the music 1 — identical, so crossing into Goldshire changes nothing outdoors.
  The Lion's Pride Inn is WMO 53 nameSet 2: the root row has ambience 170 / music 156 (tavern), group 903 has
  27 / 183. Goldshire's intro id is 0 (the 5 once read here was ExplorationLevel); Northshire Abbey's intro 67
  has no ZoneIntroMusicTable row, so none plays.

## Lua

`PlaySound` 0x009858B0 takes a number kit id (truncated) or resolves a name through the hash 0x004CCAA0, then
0x004C8FC0. `PlayMusic` 0x00985950 / `PlaySoundFile` 0x009859B0 go to 0x004C9110 as script music/sound and
always answer 1. `StopMusic` 0x00985A10 goes to 0x004C8680.

## What we implement, and what is left out

`ow::sound` opens one SDL3 audio stream at 44.1 kHz stereo and mixes every voice into it: WAVs are parsed from
RIFF chunks (PCM 8/16-bit, 1/2 channels, `WAVE_FORMAT_EXTENSIBLE` with a PCM sub-format), MP3s are streamed
from memory through the vendored dr_mp3 v0.7.5 (`third_party/dr_libs`). Decoded WAVs are cached under the
client's 16 MiB default; MP3s are not cached, matching the client's streaming split. The mixer has the
seven category volumes under the master, linear fades and linear resampling. `ZoneSounds` is the pure chooser
(slots, day/night, silences, intro delay, CVars); `SoundSystem` runs the channels and the end callbacks.
`SoundFeed` asks every tenth frame for the area under the player and the screen effect's sounds.

Not implemented: positional 3D sound, distance rolloff and the listener (the SoundEntries distance fields are
kept on the kit but unused), per-category voice caps, SoundEntriesAdvanced, the random volume/pitch flags
(0x800, 0x400), EAX/DSP providers (AreaTable's SoundProviderPref), WorldStateZoneSounds (slot 1),
WorldChunkSounds (slot 2), and glue sounds (`PlayGlueMusic`, `PlayGlueAmbience`). The audio is a software mix,
so it does not use the client's FMOD effects. The zone choice was checked with unit tests and one headless
SDL audio-disk capture on Elwynn Goldshire / the Lion's Pride Inn (2026-11-25); there was no side-by-side
waveform comparison with the original.
