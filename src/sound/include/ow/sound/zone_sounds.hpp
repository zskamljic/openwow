#pragma once

// Zone music and ambience as the client chooses them (T-0127; SoundInterface2ZoneSounds.cpp, docs/re/sound.md).
// Eleven slots (0x00B4AAB0, 0x24 bytes each) hold what each source wants: day and night music with the silence
// between tracks, and day and night ambience. The highest slot that has something wins: 0 the area under the
// player, 1 a world state's override (WorldStateZoneSounds), 2 a terrain chunk's (WorldChunkSounds), 5..7 their
// intro tunes, 10 the player's screen effect. A tick (0x004C9910) plays the winners on the music and ambience
// channels; this class is the choosing, the caller (SoundSystem) the playing. Pure: time comes in, requests go
// out, so it is tested with no audio (tests/sound_test.cpp).

#include <array>
#include <cstdint>
#include <optional>
#include <random>
#include <unordered_map>

namespace ow::sound {

inline constexpr int kZoneSlots = 11;
inline constexpr int kSlotArea = 0;
inline constexpr int kSlotWorldState = 1;
inline constexpr int kSlotChunk = 2;
inline constexpr int kSlotAreaIntro = 5;
inline constexpr int kSlotWorldStateIntro = 6;
inline constexpr int kSlotChunkIntro = 7;
inline constexpr int kSlotScreenEffect = 10;
inline constexpr int kSlotNone = 13;               // 0xD: nothing chosen (a play on it stops the channel)
inline constexpr int kSlotDisabled = 14;           // 0xE: the CVars turned it off
inline constexpr std::int32_t kMusicWait = -0x457; // 0x004C88B0's "not yet": the silence between tracks lasts

// ZoneMusic.dbc's row (0x004C8D80): [0] day, [1] night.
struct ZoneMusicRow {
    std::array<std::int32_t, 2> sound{};
    std::array<std::uint32_t, 2> silenceMin{}, silenceMax{}; // ms
};
// ZoneIntroMusicTable.dbc's row (0x004C8CF0): the same tune day and night, its replay delay in minutes.
struct ZoneIntroRow {
    std::int32_t sound = 0;
    std::uint32_t minDelayMinutes = 0;
};
// SoundAmbience.dbc's row (0x004C8C90).
struct AmbienceRow {
    std::array<std::int32_t, 2> sound{};
};

// What a channel is doing (the channel object's current entry: +0 sound, +4 slot; 0x00878730 for playing).
struct ChannelState {
    std::int32_t sound = 0;
    int slot = kSlotNone;
    bool playing = false;
};

// The CVars and states the choice reads.
struct ZoneSoundSwitches {
    bool allSound = true;      // Sound_EnableAllSound
    bool music = true;         // Sound_EnableMusic
    bool ambience = true;      // Sound_EnableAmbience
    bool musicNoDelay = false; // Sound_ZoneMusicNoDelay
    bool held = false;         // a cinematic or the glue screens hold the zone music (0x005124B0, 0x005124D0)
};

// A play the tick asks for (0x004C7140's arguments): `slot` past 10 asks the channel to stop.
struct ZonePlay {
    std::int32_t sound = 0;
    int slot = kSlotNone;
    float fadeIn = 0.0f;
    float fadeOut = 0.0f;                         // the playing sound's, the new one keeps it for when it is replaced
    float fadeOutOld = -1.0f;                     // the one being replaced fades over this; < 0: its own fadeOut
    std::uint32_t silenceMin = 0, silenceMax = 0; // music: what 0x004C8AB0 gets when the track ends
};

struct ZoneTick {
    std::optional<ZonePlay> ambience;
    std::optional<ZonePlay> music;
};

class ZoneSounds {
public:
    ZoneSounds();

    // orig: 0x004C8C90.
    void setAmbience(int slot, const std::optional<AmbienceRow>& row);
    // orig: 0x004C8D80, `id` the ZoneMusic id asked for and `row` its row. A change of what is chosen ends the
    // silence before the next track, unless the area's slots are still waiting on it (a slot past 2 ends it either
    // way); so does a positive id the table lacks.
    void setMusic(int slot, std::int32_t id, const std::optional<ZoneMusicRow>& row, std::uint32_t nowMs,
                  const ZoneSoundSwitches& on, const ChannelState& music);
    // orig: 0x004C8CF0.
    void setIntro(int slot, const std::optional<ZoneIntroRow>& row);
    // 0 day, 1 night (0x00AC3878, which 0x004C9910 sets from 0x004C9850).
    void setNight(bool night) { m_night = night ? 1 : 0; }
    [[nodiscard]] bool night() const noexcept { return m_night != 0; }

    // The ambience to play and its slot (orig: 0x004C86F0); sound 0 with kSlotNone for none.
    [[nodiscard]] std::pair<std::int32_t, int> chooseAmbience(const ZoneSoundSwitches& on) const;
    // The music to play, its slot and its silence range (orig: 0x004C88B0); kMusicWait while the silence lasts.
    struct MusicChoice {
        std::int32_t sound = 0;
        int slot = kSlotNone;
        std::uint32_t silenceMin = 0, silenceMax = 0;
    };
    [[nodiscard]] MusicChoice chooseMusic(std::uint32_t nowMs, const ZoneSoundSwitches& on,
                                          const ChannelState& music) const;

    // orig: 0x004C9910's choosing. `scriptMusic`: PlayMusic's tune holds the zone music (0x00B4AAA4).
    [[nodiscard]] ZoneTick tick(std::uint32_t nowMs, const ZoneSoundSwitches& on, const ChannelState& music,
                                const ChannelState& ambience, bool scriptMusic) const;

    // A track the tick started ended by itself (the end callbacks 0x004C9910 sets): an area track (slots 0..2)
    // waits silenceMin plus a random part of the range before the next (0x004C8AB0) if the same music is still
    // chosen, else none; an intro (5..7) may not play again for its delay (0x004C9080, minutes kept in the
    // slot's silenceMin).
    void musicEnded(const ZonePlay& ended, std::uint32_t nowMs, const ZoneSoundSwitches& on, std::mt19937& random);

    // Leaving the world ends the silence (0x004C93B0 clears 0x00B4AAA0).
    void endSilence() noexcept { m_silenceUntil = 0; }
    // The time the silence ends (0x00B4AAA0); 0 for none.
    [[nodiscard]] std::uint32_t silenceUntil() const noexcept { return m_silenceUntil; }

private:
    struct Slot {
        std::array<std::int32_t, 2> music{-1, -1};
        std::array<std::uint32_t, 2> silenceMin{}, silenceMax{};
        std::array<std::int32_t, 2> ambience{-1, -1};
    };
    [[nodiscard]] bool musicDelayOver(int slot, std::uint32_t nowMs, const ZoneSoundSwitches& on) const;
    [[nodiscard]] bool introAllowed(std::int32_t sound, int slot, std::uint32_t nowMs, const ChannelState& music) const;

    std::array<Slot, kZoneSlots> m_slots{};
    int m_night = 0;
    std::uint32_t m_silenceUntil = 0;
    std::unordered_map<std::int32_t, std::uint32_t> m_introNext; // 0x00B4ACD8: by sound id, when it may play again
};

} // namespace ow::sound
