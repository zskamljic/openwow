/// @file zone_sounds.cpp
/// The zone music and ambience choice (zone_sounds.hpp; docs/re/sound.md "Zone sounds").

#include "ow/sound/zone_sounds.hpp"

namespace ow::sound {
namespace {

constexpr float kAmbienceFade = 5.0f;      // 0x009EBF34: in and out
constexpr float kMusicFade = 4.0f;         // kSkyShapeB 0x009E8D2C: in over a playing track, and out
constexpr float kMusicFirstFade = 0.01f;   // kOneHundredth 0x009F1968: in over silence
constexpr std::uint32_t kMinuteMs = 60000; // 0x004C9080

bool isIntro(int slot) { return slot == kSlotAreaIntro || slot == kSlotWorldStateIntro || slot == kSlotChunkIntro; }
bool validSlot(int slot) { return slot >= 0 && slot < kZoneSlots; }

} // namespace

ZoneSounds::ZoneSounds() = default;

void ZoneSounds::setAmbience(int slot, const std::optional<AmbienceRow>& row) {
    if (!validSlot(slot)) {
        return;
    }
    auto& s = m_slots[static_cast<std::size_t>(slot)];
    s.ambience = row ? row->sound : std::array<std::int32_t, 2>{-1, -1};
}

void ZoneSounds::setMusic(int slot, std::int32_t id, const std::optional<ZoneMusicRow>& row, std::uint32_t nowMs,
                          const ZoneSoundSwitches& on, const ChannelState& music) {
    if (!validSlot(slot)) {
        return;
    }
    auto& s = m_slots[static_cast<std::size_t>(slot)];
    if (!row) {
        s.music = {-1, -1};
        s.silenceMin = {};
        s.silenceMax = {};
        if (id > 0) {
            m_silenceUntil = 0;
        }
        return;
    }
    s.music = row->sound;
    s.silenceMin = row->silenceMin;
    s.silenceMax = row->silenceMax;
    const auto chosen = chooseMusic(nowMs, on, music);
    const std::int32_t playing = music.playing ? music.sound : 0;
    if (chosen.sound != playing && (slot > kSlotChunk || chosen.sound != kMusicWait)) {
        m_silenceUntil = 0;
    }
}

void ZoneSounds::setIntro(int slot, const std::optional<ZoneIntroRow>& row) {
    if (!validSlot(slot)) {
        return;
    }
    auto& s = m_slots[static_cast<std::size_t>(slot)];
    if (!row) {
        s.music = {-1, -1};
        s.silenceMin = {};
        s.silenceMax = {};
        return;
    }
    // orig: the tune in both music fields and its delay in both silenceMin fields; silenceMax is left as it was.
    s.music = {row->sound, row->sound};
    s.silenceMin = {row->minDelayMinutes, row->minDelayMinutes};
}

std::pair<std::int32_t, int> ZoneSounds::chooseAmbience(const ZoneSoundSwitches& on) const {
    if (!on.allSound || !on.ambience) {
        return {0, kSlotDisabled};
    }
    for (int slot = kZoneSlots - 1; slot >= 0; --slot) {
        const auto sound = m_slots[static_cast<std::size_t>(slot)].ambience[static_cast<std::size_t>(m_night)];
        if (sound >= 0) {
            return {sound, slot};
        }
    }
    return {0, kSlotNone}; // orig: returns 0 and leaves the caller's 0xD
}

// orig: 0x004C87D0: the area's slots wait out the silence unless Sound_ZoneMusicNoDelay.
bool ZoneSounds::musicDelayOver(int slot, std::uint32_t nowMs, const ZoneSoundSwitches& on) const {
    if (slot > kSlotChunk || on.musicNoDelay) {
        return true;
    }
    return m_silenceUntil <= nowMs;
}

// orig: 0x004C8830: an intro plays when it is the one playing, or when no other intro plays and its delay is over.
bool ZoneSounds::introAllowed(std::int32_t sound, int slot, std::uint32_t nowMs, const ChannelState& music) const {
    const std::int32_t playing = music.playing ? music.sound : 0;
    if (sound == playing || !isIntro(slot)) {
        return true;
    }
    if (isIntro(music.slot)) {
        return false;
    }
    const auto it = m_introNext.find(sound);
    return it == m_introNext.end() || it->second <= nowMs;
}

ZoneSounds::MusicChoice ZoneSounds::chooseMusic(std::uint32_t nowMs, const ZoneSoundSwitches& on,
                                                const ChannelState& music) const {
    if (!on.allSound || !on.music) {
        return {.sound = 0, .slot = kSlotDisabled};
    }
    for (int slot = kZoneSlots - 1; slot >= 0; --slot) {
        if (isIntro(slot) && music.playing && isIntro(music.slot)) {
            return {.sound = music.sound, .slot = music.slot}; // an intro plays to its end
        }
        const auto& s = m_slots[static_cast<std::size_t>(slot)];
        const auto sound = s.music[static_cast<std::size_t>(m_night)];
        if (sound < 0) {
            continue;
        }
        if (!musicDelayOver(slot, nowMs, on)) {
            return {.sound = kMusicWait, .slot = 12};
        }
        if (introAllowed(sound, slot, nowMs, music)) {
            return {.sound = sound,
                    .slot = slot,
                    .silenceMin = s.silenceMin[static_cast<std::size_t>(m_night)],
                    .silenceMax = s.silenceMax[static_cast<std::size_t>(m_night)]};
        }
    }
    return {.sound = 0, .slot = kSlotNone};
}

ZoneTick ZoneSounds::tick(std::uint32_t nowMs, const ZoneSoundSwitches& on, const ChannelState& music,
                          const ChannelState& ambience, bool scriptMusic) const {
    ZoneTick out;
    if (const auto [sound, slot] = chooseAmbience(on); !ambience.playing || sound != ambience.sound) {
        // orig: type 2 AMBIENCE, looping (+0x1C = 1), in over 5 s, the old one out over 5 s.
        out.ambience = ZonePlay{.sound = sound, .slot = slot, .fadeIn = kAmbienceFade, .fadeOutOld = kAmbienceFade};
    }
    const auto choice = chooseMusic(nowMs, on, music);
    if (!scriptMusic && (!music.playing || choice.sound != music.sound) && choice.sound != kMusicWait && !on.held) {
        // orig: type 1 MUSIC, in over 0.01 s when nothing plays else 4 s, and out over 4 s when replaced.
        out.music = ZonePlay{.sound = choice.sound,
                             .slot = choice.slot,
                             .fadeIn = music.playing ? kMusicFade : kMusicFirstFade,
                             .fadeOut = kMusicFade,
                             .silenceMin = choice.silenceMin,
                             .silenceMax = choice.silenceMax};
    }
    return out;
}

void ZoneSounds::musicEnded(const ZonePlay& ended, std::uint32_t nowMs, const ZoneSoundSwitches& on,
                            std::mt19937& random) {
    if (isIntro(ended.slot)) {
        m_introNext[ended.sound] = nowMs + (ended.silenceMin * kMinuteMs); // 0x004C9080
        return;
    }
    if (ended.slot > kSlotChunk) {
        return; // orig: slot 3 clears its own slot (0x004C90C0); nothing here sets it
    }
    // orig: 0x004C8AB0 asks again with nothing playing.
    const auto chosen = chooseMusic(nowMs, on, ChannelState{});
    if (chosen.sound != ended.sound) {
        m_silenceUntil = 0;
        return;
    }
    if (ended.silenceMin < ended.silenceMax) {
        const auto extra = std::uniform_int_distribution<std::uint32_t>(0, ended.silenceMax - ended.silenceMin - 1)(random);
        m_silenceUntil = nowMs + ended.silenceMin + extra;
    } else {
        m_silenceUntil = nowMs + ended.silenceMax;
    }
}

} // namespace ow::sound
