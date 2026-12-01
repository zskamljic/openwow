#pragma once

// The client's sound (T-0127; docs/re/sound.md): an SDL3 output device that pulls from the Mixer, the SoundEntries
// kits, and the zone music and ambience channels. The rest of the client asks it to play a kit (a UI click, a
// PlaySound), a file (PlaySoundFile, PlayMusic), or tells it where the player is (the area's sounds, the screen
// effect's) and ticks it once a frame. Without an output device (none, or SDL_AUDIO_DRIVER=dummy) it keeps choosing
// and simply plays nothing.
//
// Not done (T-0127 follow-ups): positional 3D sound, rolloff and the listener (SoundEntries' distances, kept on the
// kit); the per-category voice caps (0x009F2268); SoundEntriesAdvanced; the random volume and pitch flags (0x800,
// 0x400); EAX/DSP providers (AreaTable's SoundProviderPref); WorldStateZoneSounds (slot 1) and WorldChunkSounds
// (slot 2).

#include "ow/sound/mixer.hpp"
#include "ow/sound/sound_kits.hpp"
#include "ow/sound/zone_sounds.hpp"

#include <array>
#include <cstdint>
#include <list>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace ow::core {
class CVar;
class CVarRegistry;
} // namespace ow::core
namespace ow::db {
class Database;
}
namespace ow::vfs {
class FileSystem;
}

namespace ow::sound {

// The WMO group the player links to, as WMOAreaTable keys it (World::wmoAreaLink).
struct WmoAreaKey {
    std::uint32_t wmoId = 0;
    std::uint32_t nameSet = 0;
    std::int32_t groupId = 0;
    bool interior = false;
};

// The area id under the player (orig: 0x0077FA00): the map's own area when Map.dbc names one (+0x18 of the
// runtime row, the file's AreaTableID), else the WMOAreaTable row's area of the group under the player when it
// has one, else the terrain chunk's (MCNK +0x34). 0 when none is known.
[[nodiscard]] std::uint32_t areaUnderPlayer(const db::Database& db, std::uint32_t mapId,
                                            const std::optional<WmoAreaKey>& wmo, std::optional<std::uint32_t> terrain);

// The sound ids an area asks for (0x0078EEB0 outside a WMO, 0x0078E9A0 in one): ambience (SoundAmbience), music
// (ZoneMusic), intro (ZoneIntroMusicTable); 0 for none.
struct AreaSounds {
    std::int32_t ambience = 0;
    std::int32_t music = 0;
    std::int32_t intro = 0;
    friend bool operator==(const AreaSounds&, const AreaSounds&) = default;
};
// From the area's AreaTable row, each field falling back to its parent zone's when 0 (0x0078EEB0); in a WMO, the
// group's WMOAreaTable row and then the WMO's own (group -1) row first, and outdoors (MOGP 0x8) the area's after
// them when neither has the field (0x0078E9A0 with its interior flag clear).
[[nodiscard]] AreaSounds areaSounds(const db::Database& db, std::uint32_t areaId, const std::optional<WmoAreaKey>& wmo);

class SoundSystem {
public:
    // Opens the default output device (logged, and silent, when there is none).
    SoundSystem(const vfs::FileSystem& fs, const db::Database& db, const core::CVarRegistry& cvars);
    ~SoundSystem();
    SoundSystem(const SoundSystem&) = delete;
    SoundSystem& operator=(const SoundSystem&) = delete;
    SoundSystem(SoundSystem&&) = delete;
    SoundSystem& operator=(SoundSystem&&) = delete;

    [[nodiscard]] bool hasDevice() const noexcept { return m_device != nullptr; }

    // The kit id PlaySound("name") plays, 0 for none (0x004CCAA0).
    [[nodiscard]] std::uint32_t kitId(std::string_view name) const { return m_kits.idByName(name); }
    // A UI sound: the kit on no channel, never looping (0x004C8FC0 -> 0x004C6A40 with no handle).
    void playUiKit(std::uint32_t id);
    // A kit from the game world (a spell kit through 0x006F7E40): SFX on no channel, with the SoundEntries
    // 0x200 loop flag deciding whether it repeats. There is no listener position yet, so the client's switch
    // to the AMBIENCE category when the listener is at the sound's source (0x006F7F56) is not made.
    // Returns the voice (none when nothing plays), for a caller that stops it again (a missile's sound, 0x00703410).
    VoiceId playGameKit(std::uint32_t id);
    // PlaySoundFile (ScriptSound, once) and PlayMusic (ScriptMusic, looped; holds the zone music until StopMusic)
    // (0x004C9110); false when it cannot.
    bool playFile(std::string_view path, Category category);
    // StopMusic (0x004C8680): PlayMusic's tune out over 0.5 s and the zone music free again.
    void stopScriptMusic();
    // StopAllSFX and the like.
    void stopCategory(Category category, float seconds) { m_mixer.stopCategory(category, seconds); }

    // The area under the player changed (0x0078EEB0 / 0x0078E9A0 into slots 0 and 5).
    void setAreaSounds(const AreaSounds& sounds);
    // The screen effect's (0x004C8FA0 into slot 10): SoundAmbience and ZoneMusic ids, 0 for none.
    void setScreenEffectSounds(std::uint32_t ambience, std::uint32_t music);
    // Once a frame: the volumes from their CVars, and in the world day or night from the game time (hour, minute)
    // and the zone tick (0x004C9910, which entering the world registers, 0x004C9BD0). `held`: a cinematic holds the
    // zone music.
    void tick(bool inWorld, std::optional<std::pair<int, int>> gameTime, bool held);
    // Leaving the world (World_LeaveToGlue 0x00406510 -> 0x004C9BF0): the zone channels stop and the silence ends
    // (0x004C93B0); the next area is set anew.
    void leaveWorld();

    [[nodiscard]] const ZoneSounds& zone() const noexcept { return m_zone; }
    [[nodiscard]] Mixer& mixer() noexcept { return m_mixer; }

private:
    struct Device;
    // One of the two zone channels (0x004C7140: a current and an other entry, swapped on each change).
    struct Channel {
        struct Entry {
            VoiceId voice;
            ZonePlay play;
        };
        std::array<Entry, 2> entries{};
        std::size_t current = 0;
    };
    [[nodiscard]] ChannelState state(const Channel& channel) const;
    void playOnChannel(Channel& channel, const ZonePlay& play, Category category, bool loop);
    [[nodiscard]] VoiceId playKit(std::uint32_t id, Category category, float fadeIn, std::optional<bool> loop);
    [[nodiscard]] std::unique_ptr<Source> open(const std::string& path);
    [[nodiscard]] ZoneSoundSwitches switches() const;
    [[nodiscard]] std::uint32_t nowMs() const;
    [[nodiscard]] static float cvarFloat(const core::CVar* cvar, float fallback);
    [[nodiscard]] static bool cvarBool(const core::CVar* cvar, bool fallback);

    const vfs::FileSystem& m_fs;
    const db::Database& m_db;
    Mixer m_mixer;
    SoundKits m_kits;
    ZoneSounds m_zone;
    // NOLINTNEXTLINE(bugprone-random-generator-seed,cert-msc32-c,cert-msc51-cpp) the client seeds its CRandom 0 too
    std::mt19937 m_random{0}; // the client's CRandom (0x00B4AD00, seeded 0) is not reproduced, only its seed
    std::unique_ptr<Device> m_device;
    Channel m_music, m_ambience;
    VoiceId m_scriptMusic;
    AreaSounds m_area{.ambience = -1, .music = -1, .intro = -1};
    std::pair<std::uint32_t, std::uint32_t> m_screenEffect{0, 0};
    std::unordered_map<std::string, bool> m_failed; // a file that would not open, logged once

    // Decoded WAVs, most recent first, within the client's Sound_MaxCacheSizeInBytes default (16 MiB).
    std::list<std::pair<std::string, std::shared_ptr<const Pcm>>> m_cache;
    std::size_t m_cacheBytes = 0;

    struct Vars {
        const core::CVar* allSound = nullptr;
        const core::CVar* sfx = nullptr;
        const core::CVar* music = nullptr;
        const core::CVar* ambience = nullptr;
        const core::CVar* musicNoDelay = nullptr;
        const core::CVar* master = nullptr;
        const core::CVar* sfxVolume = nullptr;
        const core::CVar* musicVolume = nullptr;
        const core::CVar* ambienceVolume = nullptr;
    } m_vars;
    std::uint64_t m_startTicks = 0;
};

} // namespace ow::sound
