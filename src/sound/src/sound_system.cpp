/// @file sound_system.cpp
/// The output device, the kits and the zone channels (sound_system.hpp; docs/re/sound.md).

#include "ow/sound/sound_system.hpp"

#include "ow/core/cvar.hpp"
#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/vfs/filesystem.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <vector>

namespace ow::sound {

namespace sch = db::schema;

namespace {

constexpr std::size_t kCacheBudget = 16UZ * 1024 * 1024; // Sound_MaxCacheSizeInBytes' default
constexpr float kScriptMusicFade = 0.5f;                 // kHalf, 0x004C8680
constexpr int kDayStart = (5 * 60) + 30;                 // 0x004C9850: 5:30 ...
constexpr int kDayEnd = 21 * 60;                         // ... to 21:00

std::optional<db::RecordView> areaRow(const db::Database& db, std::uint32_t id) {
    const auto table = db.table<sch::AreaTable>();
    if (!table || id == 0) {
        return std::nullopt;
    }
    return table->get().find(id);
}

// orig: 0x00990560: the WMOAreaTable row with these three fields.
std::optional<db::RecordView> wmoRow(const db::Database& db, std::uint32_t wmoId, std::uint32_t nameSet,
                                     std::int32_t groupId) {
    const auto table = db.table<sch::WmoAreaTable>();
    if (!table) {
        return std::nullopt;
    }
    for (const auto& row : table->get()) {
        if (row.getUInt32(sch::WmoAreaTable::kWmoId) == wmoId &&
            row.getUInt32(sch::WmoAreaTable::kNameSet) == nameSet &&
            row.getInt32(sch::WmoAreaTable::kGroupId) == groupId) {
            return row;
        }
    }
    return std::nullopt;
}

// The first of the rows whose field is nonzero, 0 when none is.
std::int32_t firstSet(std::initializer_list<std::pair<const std::optional<db::RecordView>*, std::size_t>> fields) {
    for (const auto& [row, offset] : fields) {
        if (*row) {
            if (const auto v = (*row)->getInt32(offset); v != 0) {
                return v;
            }
        }
    }
    return 0;
}

} // namespace

std::uint32_t areaUnderPlayer(const db::Database& db, std::uint32_t mapId, const std::optional<WmoAreaKey>& wmo,
                              std::optional<std::uint32_t> terrain) {
    if (const auto maps = db.table<sch::Map>()) {
        if (const auto map = maps->get().find(mapId)) {
            if (const auto area = map->getUInt32(sch::Map::kAreaTableId); area != 0) {
                return area;
            }
        }
    }
    if (wmo) {
        if (const auto row = wmoRow(db, wmo->wmoId, wmo->nameSet, wmo->groupId)) {
            if (const auto area = row->getUInt32(sch::WmoAreaTable::kAreaId); area != 0) {
                return area;
            }
        }
    }
    return terrain.value_or(0);
}

AreaSounds areaSounds(const db::Database& db, std::uint32_t areaId, const std::optional<WmoAreaKey>& wmo) {
    // orig: 0x0078F020: an area with a parent is that zone's sub-area; one without is the zone itself.
    std::optional<db::RecordView> area = areaRow(db, areaId);
    std::optional<db::RecordView> zone;
    if (area) {
        if (const auto parent = area->getUInt32(sch::AreaTable::kParentAreaId); parent != 0) {
            zone = areaRow(db, parent);
        } else {
            zone = area;
            area.reset();
        }
    }
    std::optional<db::RecordView> group;
    std::optional<db::RecordView> root;
    if (wmo) {
        group = wmoRow(db, wmo->wmoId, wmo->nameSet, wmo->groupId);
        root = wmoRow(db, wmo->wmoId, wmo->nameSet, -1);
    }
    const auto pick = [&](std::size_t wmoField, std::size_t areaField) {
        if (const auto v = firstSet({{&group, wmoField}, {&root, wmoField}}); v != 0 || (wmo && wmo->interior)) {
            return v;
        }
        return firstSet({{&area, areaField}, {&zone, areaField}});
    };
    return AreaSounds{
        .ambience = pick(sch::WmoAreaTable::kAmbienceId, sch::AreaTable::kAmbienceId),
        .music = pick(sch::WmoAreaTable::kZoneMusic, sch::AreaTable::kZoneMusic),
        .intro = pick(sch::WmoAreaTable::kIntroSound, sch::AreaTable::kIntroSound),
    };
}

// The SDL3 output: a stream at the mixer's format whose callback mixes as much as the device asks for.
struct SoundSystem::Device {
    SDL_AudioStream* stream = nullptr;
    Mixer* mixer = nullptr;
    std::vector<float> scratch = std::vector<float>(4096UZ * 2);

    static void SDLCALL feed(void* user, SDL_AudioStream* stream, int additional, int /*total*/) {
        auto* self = static_cast<Device*>(user);
        auto frames = static_cast<std::size_t>(additional) / (sizeof(float) * 2);
        while (frames > 0) {
            const std::size_t n = std::min(frames, self->scratch.size() / 2);
            const std::span<float> out(self->scratch.data(), n * 2);
            self->mixer->mix(out);
            SDL_PutAudioStreamData(stream, out.data(), static_cast<int>(out.size_bytes()));
            frames -= n;
        }
    }
    // The default output, pulling from `mixer`; null (logged) when there is none.
    static std::unique_ptr<Device> open(Mixer& mixer) {
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
            log::warn("sound: no audio: {}", SDL_GetError());
            return nullptr;
        }
        auto device = std::make_unique<Device>();
        device->mixer = &mixer;
        const SDL_AudioSpec spec{.format = SDL_AUDIO_F32, .channels = 2, .freq = static_cast<int>(kOutputRate)};
        device->stream =
            SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &Device::feed, device.get());
        if (device->stream == nullptr) {
            log::warn("sound: cannot open the output device: {}", SDL_GetError());
            return nullptr; // ~Device quits the subsystem
        }
        SDL_ResumeAudioStreamDevice(device->stream);
        const char* driver = SDL_GetCurrentAudioDriver();
        log::info("sound: output on the {} driver", driver != nullptr ? driver : "?");
        return device;
    }
    Device() = default;
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;
    Device(Device&&) = delete;
    Device& operator=(Device&&) = delete;
    ~Device() {
        if (stream != nullptr) {
            SDL_DestroyAudioStream(stream); // closes the device; the callback has returned for good
        }
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
};

SoundSystem::SoundSystem(const vfs::FileSystem& fs, const db::Database& db, const core::CVarRegistry& cvars)
    : m_fs(fs), m_db(db), m_kits(db), m_startTicks(SDL_GetTicks()) {
    m_vars = Vars{
        .allSound = cvars.find("Sound_EnableAllSound"),
        .sfx = cvars.find("Sound_EnableSFX"),
        .music = cvars.find("Sound_EnableMusic"),
        .ambience = cvars.find("Sound_EnableAmbience"),
        .musicNoDelay = cvars.find("Sound_ZoneMusicNoDelay"),
        .master = cvars.find("Sound_MasterVolume"),
        .sfxVolume = cvars.find("Sound_SFXVolume"),
        .musicVolume = cvars.find("Sound_MusicVolume"),
        .ambienceVolume = cvars.find("Sound_AmbienceVolume"),
    };
    m_device = Device::open(m_mixer);
}

SoundSystem::~SoundSystem() = default;

std::uint32_t SoundSystem::nowMs() const { return static_cast<std::uint32_t>(SDL_GetTicks() - m_startTicks); }

float SoundSystem::cvarFloat(const core::CVar* cvar, float fallback) {
    return cvar != nullptr ? cvar->getFloat() : fallback;
}

bool SoundSystem::cvarBool(const core::CVar* cvar, bool fallback) {
    return cvar != nullptr ? cvar->getBool() : fallback;
}

ZoneSoundSwitches SoundSystem::switches() const {
    return ZoneSoundSwitches{
        .allSound = cvarBool(m_vars.allSound, true),
        .music = cvarBool(m_vars.music, true),
        .ambience = cvarBool(m_vars.ambience, true),
        .musicNoDelay = cvarBool(m_vars.musicNoDelay, false),
        .held = false,
    };
}

std::unique_ptr<Source> SoundSystem::open(const std::string& path) {
    if (m_failed.contains(path)) {
        return nullptr;
    }
    const auto fail = [&](std::string_view why) -> std::unique_ptr<Source> {
        log::warn("sound: {}: {}", path, why);
        m_failed.emplace(path, true);
        return nullptr;
    };
    if (core::iendsWith(path, ".mp3")) {
        auto bytes = m_fs.read(path);
        if (!bytes) {
            return fail("not in the archives");
        }
        auto source = mp3Source(std::move(*bytes));
        return source ? std::move(*source) : fail(source.error());
    }
    if (const auto it = std::ranges::find(m_cache, path, &decltype(m_cache)::value_type::first); it != m_cache.end()) {
        m_cache.splice(m_cache.begin(), m_cache, it);
        return pcmSource(it->second);
    }
    const auto bytes = m_fs.read(path);
    if (!bytes) {
        return fail("not in the archives");
    }
    auto pcm = decodeWav(*bytes);
    if (!pcm) {
        return fail(pcm.error());
    }
    auto shared = std::make_shared<const Pcm>(std::move(*pcm));
    m_cacheBytes += shared->bytes();
    m_cache.emplace_front(path, shared);
    while (m_cacheBytes > kCacheBudget && m_cache.size() > 1) {
        m_cacheBytes -= m_cache.back().second->bytes();
        m_cache.pop_back();
    }
    return pcmSource(std::move(shared));
}

// orig: 0x004C6A40's checks and play: all sound on, the category's own switch, a file from the kit's bag.
VoiceId SoundSystem::playKit(std::uint32_t id, Category category, float fadeIn, std::optional<bool> loop) {
    auto* kit = m_kits.find(id);
    if (kit == nullptr || !cvarBool(m_vars.allSound, true)) {
        return {};
    }
    if ((category == Category::Sfx && !cvarBool(m_vars.sfx, true)) ||
        ((category == Category::Music || category == Category::ScriptMusic) && !cvarBool(m_vars.music, true)) ||
        (category == Category::Ambience && !cvarBool(m_vars.ambience, true))) {
        return {};
    }
    const auto file = pickKitFile(*kit, m_random);
    if (!file) {
        return {};
    }
    auto source = open(kit->files[*file]);
    if (source == nullptr) {
        return {};
    }
    return m_mixer.play(std::move(source), VoiceParams{
                                               .category = category,
                                               .volume = kit->volume,
                                               .fadeIn = fadeIn,
                                               .loop = loop.value_or((kit->flags & kKitLoops) != 0),
                                           });
}

void SoundSystem::playUiKit(std::uint32_t id) { (void)playKit(id, Category::Sfx, 0.0f, false); }

VoiceId SoundSystem::playGameKit(std::uint32_t id) { return playKit(id, Category::Sfx, 0.0f, std::nullopt); }

bool SoundSystem::playFile(std::string_view path, Category category) {
    if (!cvarBool(m_vars.allSound, true) || (category == Category::ScriptMusic && !cvarBool(m_vars.music, true))) {
        return false;
    }
    auto source = open(std::string(path));
    if (source == nullptr) {
        return false;
    }
    const auto voice =
        m_mixer.play(std::move(source),
                     VoiceParams{.category = category, .volume = 1.0f, .loop = category != Category::ScriptSound});
    if (voice && category == Category::ScriptMusic) {
        // orig: 0x004C9110 sets 0x00B4AAA4 and stops the zone music (0x004C6450).
        if (m_scriptMusic) {
            m_mixer.stop(m_scriptMusic, 0.0f); // one script music handle (0x00B4AC3C)
        }
        m_scriptMusic = voice;
        const auto& cur = m_music.entries[m_music.current];
        m_mixer.stop(cur.voice, cur.play.fadeOut);
    }
    return static_cast<bool>(voice);
}

// orig: Script_StopMusic 0x00985A10 -> 0x004C8680.
void SoundSystem::stopScriptMusic() {
    m_mixer.stop(m_scriptMusic, kScriptMusicFade);
    m_scriptMusic = {};
}

ChannelState SoundSystem::state(const Channel& channel) const {
    const auto& cur = channel.entries[channel.current];
    return ChannelState{.sound = cur.play.sound, .slot = cur.play.slot, .playing = m_mixer.playing(cur.voice)};
}

// orig: 0x004C7140 (immediate = 0, the only way the tick calls it here).
void SoundSystem::playOnChannel(Channel& channel, const ZonePlay& play, Category category, bool loop) {
    auto& cur = channel.entries[channel.current];
    auto& other = channel.entries[1 - channel.current];
    const char* kind = category == Category::Music ? "music" : "ambience";
    if (play.slot >= kZoneSlots) {
        if (m_mixer.playing(cur.voice)) {
            log::info("sound: {} {} stops (slot {})", kind, cur.play.sound, play.slot);
        }
        m_mixer.stop(cur.voice, cur.play.fadeOut); // the playing one's own fade
        cur.play = ZonePlay{.sound = 0, .slot = play.slot};
        return;
    }
    if (play.sound == cur.play.sound && m_mixer.playing(cur.voice)) {
        return;
    }
    const float oldFade = play.fadeOutOld >= 0.0f ? play.fadeOutOld : cur.play.fadeOut;
    if (play.sound == other.play.sound && m_mixer.audible(other.voice)) {
        m_mixer.resume(other.voice, play.fadeIn); // back to the one fading out
        m_mixer.stop(cur.voice, oldFade);
        channel.current = 1 - channel.current;
        return;
    }
    const auto voice = playKit(static_cast<std::uint32_t>(play.sound), category, play.fadeIn,
                               loop ? std::optional(true) : std::nullopt);
    if (!voice) {
        return; // orig: a failed play leaves the channel as it was
    }
    const auto* kit = m_kits.find(static_cast<std::uint32_t>(play.sound));
    log::info("sound: {} {} \"{}\" from slot {} (in {:.2f} s, the old out over {:.2f} s)", kind, play.sound,
              kit != nullptr ? kit->name : "", play.slot, play.fadeIn, oldFade);
    m_mixer.stop(other.voice, 0.0f);
    m_mixer.stop(cur.voice, oldFade);
    other = Channel::Entry{.voice = voice, .play = play};
    channel.current = 1 - channel.current;
}

void SoundSystem::setAreaSounds(const AreaSounds& sounds) {
    if (sounds == m_area) {
        return;
    }
    m_area = sounds;
    log::debug("sound: area sounds: ambience {}, music {}, intro {}", sounds.ambience, sounds.music, sounds.intro);
    const auto on = switches();
    const auto music = state(m_music);
    std::optional<AmbienceRow> ambience;
    if (const auto table = m_db.table<sch::SoundAmbience>()) {
        if (const auto row = table->get().find(static_cast<std::uint32_t>(sounds.ambience))) {
            ambience = AmbienceRow{
                .sound = {row->getInt32(sch::SoundAmbience::kDay), row->getInt32(sch::SoundAmbience::kNight)},
            };
        }
    }
    m_zone.setAmbience(kSlotArea, ambience);
    std::optional<ZoneIntroRow> intro;
    if (const auto table = m_db.table<sch::ZoneIntroMusicTable>()) {
        if (const auto row = table->get().find(static_cast<std::uint32_t>(sounds.intro))) {
            intro = ZoneIntroRow{
                .sound = row->getInt32(sch::ZoneIntroMusicTable::kSoundId),
                .minDelayMinutes = row->getUInt32(sch::ZoneIntroMusicTable::kMinDelayMinutes),
            };
        }
    }
    m_zone.setIntro(kSlotAreaIntro, intro);
    std::optional<ZoneMusicRow> zoneMusic;
    if (const auto table = m_db.table<sch::ZoneMusic>()) {
        if (const auto row = table->get().find(static_cast<std::uint32_t>(sounds.music))) {
            zoneMusic = ZoneMusicRow{
                .sound = {row->getInt32(sch::ZoneMusic::kSoundDay), row->getInt32(sch::ZoneMusic::kSoundNight)},
                .silenceMin =
                    {
                        row->getUInt32(sch::ZoneMusic::kSilenceMinDay),
                        row->getUInt32(sch::ZoneMusic::kSilenceMinNight),
                    },
                .silenceMax =
                    {
                        row->getUInt32(sch::ZoneMusic::kSilenceMaxDay),
                        row->getUInt32(sch::ZoneMusic::kSilenceMaxNight),
                    },
            };
        }
    }
    m_zone.setMusic(kSlotArea, sounds.music, zoneMusic, nowMs(), on, music);
}

void SoundSystem::setScreenEffectSounds(std::uint32_t ambience, std::uint32_t music) {
    if (m_screenEffect == std::pair{ambience, music}) {
        return;
    }
    m_screenEffect = {ambience, music};
    std::optional<AmbienceRow> amb;
    if (const auto table = m_db.table<sch::SoundAmbience>(); table && ambience != 0) {
        if (const auto row = table->get().find(ambience)) {
            amb = AmbienceRow{
                .sound = {row->getInt32(sch::SoundAmbience::kDay), row->getInt32(sch::SoundAmbience::kNight)},
            };
        }
    }
    m_zone.setAmbience(kSlotScreenEffect, amb);
    std::optional<ZoneMusicRow> zoneMusic;
    if (const auto table = m_db.table<sch::ZoneMusic>(); table && music != 0) {
        if (const auto row = table->get().find(music)) {
            zoneMusic = ZoneMusicRow{
                .sound = {row->getInt32(sch::ZoneMusic::kSoundDay), row->getInt32(sch::ZoneMusic::kSoundNight)},
                .silenceMin =
                    {
                        row->getUInt32(sch::ZoneMusic::kSilenceMinDay),
                        row->getUInt32(sch::ZoneMusic::kSilenceMinNight),
                    },
                .silenceMax =
                    {
                        row->getUInt32(sch::ZoneMusic::kSilenceMaxDay),
                        row->getUInt32(sch::ZoneMusic::kSilenceMaxNight),
                    },
            };
        }
    }
    m_zone.setMusic(kSlotScreenEffect, static_cast<std::int32_t>(music), zoneMusic, nowMs(), switches(),
                    state(m_music));
}

void SoundSystem::leaveWorld() {
    for (auto* channel : {&m_music, &m_ambience}) {
        for (auto& entry : channel->entries) {
            m_mixer.stop(entry.voice, 0.0f);
            entry = Channel::Entry{};
        }
    }
    m_mixer.stop(m_scriptMusic, kScriptMusicFade);
    m_scriptMusic = {};
    m_zone.endSilence();
    m_area = AreaSounds{.ambience = -1, .music = -1, .intro = -1};
}

void SoundSystem::tick(bool inWorld, std::optional<std::pair<int, int>> gameTime, bool held) {
    m_mixer.setMasterVolume(cvarFloat(m_vars.master, 1.0f));
    m_mixer.setCategoryVolume(Category::Sfx, cvarFloat(m_vars.sfxVolume, 1.0f));
    m_mixer.setCategoryVolume(Category::Music, cvarFloat(m_vars.musicVolume, 0.4f));
    m_mixer.setCategoryVolume(Category::ScriptMusic, cvarFloat(m_vars.musicVolume, 0.4f));
    m_mixer.setCategoryVolume(Category::Ambience, cvarFloat(m_vars.ambienceVolume, 0.6f));
    if (m_scriptMusic && !m_mixer.audible(m_scriptMusic)) {
        m_scriptMusic = {};
    }
    if (!inWorld) {
        return;
    }
    if (gameTime) {
        const int t = (gameTime->first * 60) + gameTime->second;
        m_zone.setNight(t < kDayStart || t >= kDayEnd);
    }
    const auto now = nowMs();
    auto on = switches();
    on.held = held;

    // A track that ended by itself: what the end callback would have done.
    auto& cur = m_music.entries[m_music.current];
    if (cur.voice && !m_mixer.audible(cur.voice)) {
        if (cur.play.slot < kZoneSlots) {
            m_zone.musicEnded(cur.play, now, on, m_random);
        }
        cur.voice = {};
    }
    const auto out = m_zone.tick(now, on, state(m_music), state(m_ambience), static_cast<bool>(m_scriptMusic));
    if (out.ambience) {
        playOnChannel(m_ambience, *out.ambience, Category::Ambience, true);
    }
    if (out.music) {
        playOnChannel(m_music, *out.music, Category::Music, false);
    }
}

} // namespace ow::sound
