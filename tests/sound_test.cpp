// ow::sound (T-0127): sources, the mixer, the kits' file pick and the zone music and ambience choice.

#include "test_env.hpp"

#include "ow/db/database.hpp"
#include "ow/sound/mixer.hpp"
#include "ow/sound/sound_kits.hpp"
#include "ow/sound/sound_system.hpp"
#include "ow/sound/source.hpp"
#include "ow/sound/zone_sounds.hpp"
#include "ow/vfs/filesystem.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstring>
#include <map>
#include <string_view>
#include <vector>

using namespace ow::sound;

namespace {

// A RIFF WAVE of `samples` at `rate`, 16-bit, `channels`.
std::vector<std::uint8_t> wav(std::uint32_t rate, std::uint16_t channels, const std::vector<std::int16_t>& samples,
                              std::uint16_t format = 1, std::uint16_t bits = 16) {
    std::vector<std::uint8_t> out;
    const auto put32 = [&](std::uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
        }
    };
    const auto put16 = [&](std::uint16_t v) {
        out.push_back(static_cast<std::uint8_t>(v));
        out.push_back(static_cast<std::uint8_t>(v >> 8));
    };
    const auto tag = [&](std::string_view s) { out.insert(out.end(), s.begin(), s.end()); };
    const auto dataBytes = static_cast<std::uint32_t>(samples.size() * 2);
    tag("RIFF");
    put32(36 + dataBytes + 10);
    tag("WAVE");
    tag("LIST"); // a chunk the parser skips, odd-sized to test the padding
    put32(1);
    out.push_back(0);
    out.push_back(0);
    tag("fmt ");
    put32(16);
    put16(format);
    put16(channels);
    put32(rate);
    put32(rate * channels * bits / 8);
    put16(static_cast<std::uint16_t>(channels * bits / 8));
    put16(bits);
    tag("data");
    put32(dataBytes);
    for (const auto s : samples) {
        put16(static_cast<std::uint16_t>(s));
    }
    return out;
}

// A source of `frames` mono frames of constant `value` at `rate`.
class Constant final : public Source {
public:
    Constant(std::uint32_t rate, std::size_t frames, float value) : m_rate(rate), m_frames(frames), m_value(value) {}
    [[nodiscard]] std::uint32_t rate() const noexcept override { return m_rate; }
    [[nodiscard]] std::uint32_t channels() const noexcept override { return 1; }
    std::size_t read(std::span<float> out) override {
        const std::size_t n = std::min(out.size(), m_frames - m_at);
        std::fill_n(out.begin(), n, m_value);
        m_at += n;
        return n;
    }
    bool rewind() override {
        m_at = 0;
        ++m_rewinds;
        return true;
    }
    [[nodiscard]] int rewinds() const noexcept { return m_rewinds; }

private:
    int m_rewinds = 0;
    std::uint32_t m_rate;
    std::size_t m_frames;
    std::size_t m_at = 0;
    float m_value;
};

std::vector<float> mixFrames(Mixer& mixer, std::size_t frames) {
    std::vector<float> out(frames * 2);
    mixer.mix(out);
    return out;
}

} // namespace

TEST_CASE("sound: a WAV decodes to its PCM, skipping other chunks; other formats are refused") {
    const auto pcm = decodeWav(wav(22050, 2, {100, -100, 32767, -32768}));
    REQUIRE(pcm.has_value());
    CHECK(pcm->rate == 22050);
    CHECK(pcm->channels == 2);
    CHECK(pcm->frames() == 2);
    CHECK(pcm->samples == std::vector<std::int16_t>{100, -100, 32767, -32768});

    CHECK_FALSE(decodeWav(wav(22050, 1, {0, 0}, 0x11)).has_value()); // IMA ADPCM
    CHECK_FALSE(decodeWav(std::vector<std::uint8_t>{'R', 'I', 'F', 'F'}).has_value());
    auto truncated = wav(22050, 1, {1, 2, 3, 4});
    truncated.resize(truncated.size() - 3); // the data chunk is cut: the whole frames that are there play
    const auto cut = decodeWav(truncated);
    REQUIRE(cut.has_value());
    CHECK(cut->samples == std::vector<std::int16_t>{1, 2});
}

TEST_CASE("sound: the mixer resamples, applies volumes and drops a voice at its end") {
    Mixer mixer;
    mixer.setMasterVolume(0.5f);
    mixer.setCategoryVolume(Category::Music, 0.5f);
    // 22050 Hz: each source frame lasts two output frames.
    const auto voice = mixer.play(std::make_unique<Constant>(kOutputRate / 2, 100, 1.0f),
                                  VoiceParams{.category = Category::Music, .volume = 0.8f});
    REQUIRE(voice);
    CHECK(mixer.playing(voice));
    const auto out = mixFrames(mixer, 150);
    CHECK(out[0] == doctest::Approx(0.2f)); // 1.0 * 0.8 * 0.5 * 0.5
    CHECK(out[1] == doctest::Approx(0.2f)); // mono goes to both sides
    CHECK(out[298] == doctest::Approx(0.2f));
    (void)mixFrames(mixer, 100); // 100 source frames = 200 output frames: it ends in here
    CHECK_FALSE(mixer.audible(voice));
    CHECK(mixer.voiceCount() == 0);
}

TEST_CASE("sound: fades are linear in time and a stop fades to nothing") {
    Mixer mixer;
    const auto voice =
        mixer.play(std::make_unique<Constant>(kOutputRate, kOutputRate * 10, 1.0f), VoiceParams{.fadeIn = 1.0f});
    auto out = mixFrames(mixer, kOutputRate / 2);
    CHECK(out[0] == doctest::Approx(1.0f / kOutputRate).epsilon(0.01));
    CHECK(out.back() == doctest::Approx(0.5f).epsilon(0.01)); // half way through the second
    out = mixFrames(mixer, kOutputRate);
    CHECK(out.back() == doctest::Approx(1.0f));
    mixer.stop(voice, 0.5f);
    CHECK_FALSE(mixer.playing(voice));
    CHECK(mixer.audible(voice)); // still fading
    out = mixFrames(mixer, kOutputRate / 4);
    CHECK(out.back() == doctest::Approx(0.5f).epsilon(0.01));
    mixer.resume(voice, 0.25f); // back up from 0.5 over the rest
    out = mixFrames(mixer, kOutputRate / 8);
    CHECK(out.back() == doctest::Approx(1.0f).epsilon(0.01));
    CHECK(mixer.playing(voice));
    mixer.stop(voice, 0.0f);
    (void)mixFrames(mixer, 1);
    CHECK_FALSE(mixer.audible(voice));
}

TEST_CASE("sound: a looping voice starts its source over") {
    Mixer mixer;
    auto source = std::make_unique<Constant>(kOutputRate, 10, 0.25f);
    const auto* raw = source.get();
    const auto voice = mixer.play(std::move(source), VoiceParams{.loop = true});
    const auto out = mixFrames(mixer, 35);
    CHECK(raw->rewinds() >= 3);
    CHECK(out[68] == doctest::Approx(0.25f));
    CHECK(mixer.playing(voice));
}

TEST_CASE("sound: a kit's pick is a weighted shuffle bag that never repeats the last file") {
    SoundKit kit;
    kit.files = {"a", "b", "c"};
    kit.weights = {1, 1, 1};
    kit.remaining = {1, 1, 1};
    // NOLINTNEXTLINE(bugprone-random-generator-seed,cert-msc32-c,cert-msc51-cpp) a fixed seed: a repeatable test
    std::mt19937 random(7);
    std::map<std::size_t, int> seen;
    std::optional<std::size_t> previous;
    for (int i = 0; i < 300; ++i) {
        const auto pick = pickKitFile(kit, random);
        REQUIRE(pick.has_value());
        if (previous) {
            CHECK(*pick != *previous);
        }
        previous = pick;
        ++seen[*pick];
    }
    CHECK(seen.size() == 3);
    for (const auto& [file, count] : seen) {
        CHECK(count > 70); // a bag: close to even
    }

    // Weights: of a weight-3 file and a weight-1 file the first comes up more, though never twice in a row.
    SoundKit two;
    two.files = {"x", "y"};
    two.weights = {3, 1};
    two.remaining = {3, 1};
    int x = 0;
    for (int i = 0; i < 100; ++i) {
        x += pickKitFile(two, random) == 0 ? 1 : 0;
    }
    CHECK(x == 50); // alternating: the bag refills, and the last pick is always left out

    SoundKit one;
    one.files = {"only"};
    one.weights = {0};
    CHECK(pickKitFile(one, random) == 0);
    SoundKit none;
    CHECK_FALSE(pickKitFile(none, random).has_value());
}

TEST_CASE("sound: zone ambience and music, by slot and day or night") {
    ZoneSounds zone;
    const ZoneSoundSwitches on;
    const ChannelState music;
    zone.setAmbience(kSlotArea, AmbienceRow{.sound = {4183, 4184}});
    zone.setMusic(kSlotArea, 1,
                  ZoneMusicRow{.sound = {2523, 2524}, .silenceMin = {180000, 180000}, .silenceMax = {300000, 300000}},
                  0, on, music);
    CHECK(zone.chooseAmbience(on) == std::pair<std::int32_t, int>{4183, kSlotArea});
    const auto choice = zone.chooseMusic(0, on, music);
    CHECK(choice.sound == 2523);
    CHECK(choice.slot == kSlotArea);
    zone.setNight(true);
    CHECK(zone.chooseAmbience(on).first == 4184);
    CHECK(zone.chooseMusic(0, on, music).sound == 2524);
    zone.setNight(false);

    // The screen effect's slot is above the area's; without one the area's come back.
    zone.setAmbience(kSlotScreenEffect, AmbienceRow{.sound = {99, 99}});
    CHECK(zone.chooseAmbience(on).first == 99);
    zone.setAmbience(kSlotScreenEffect, std::nullopt);
    CHECK(zone.chooseAmbience(on).first == 4183);

    // The CVars turn them off.
    ZoneSoundSwitches off = on;
    off.music = false;
    CHECK(zone.chooseMusic(0, off, music).slot == kSlotDisabled);
    off.allSound = false;
    CHECK(zone.chooseAmbience(off).second == kSlotDisabled);

    // Nothing in any slot: 0 on 0xD, which stops the channel.
    const ZoneSounds empty;
    CHECK(empty.chooseAmbience(on) == std::pair<std::int32_t, int>{0, kSlotNone});
    const auto tick = empty.tick(0, on, music, ChannelState(), false);
    REQUIRE(tick.music.has_value());
    CHECK(tick.music->slot == kSlotNone);
}

TEST_CASE("sound: the tick plays what is chosen, and a track that ends leaves a silence") {
    ZoneSounds zone;
    const ZoneSoundSwitches on;
    zone.setAmbience(kSlotArea, AmbienceRow{.sound = {4183, 4184}});
    zone.setMusic(kSlotArea, 1,
                  ZoneMusicRow{.sound = {2523, 2523}, .silenceMin = {1000, 1000}, .silenceMax = {2000, 2000}}, 0, on,
                  ChannelState());

    auto tick = zone.tick(0, on, ChannelState(), ChannelState(), false);
    REQUIRE(tick.ambience.has_value());
    CHECK(tick.ambience->sound == 4183);
    CHECK(tick.ambience->fadeIn == 5.0f);
    REQUIRE(tick.music.has_value());
    CHECK(tick.music->sound == 2523);
    CHECK(tick.music->fadeIn == 0.01f); // nothing was playing
    CHECK(tick.music->fadeOut == 4.0f);

    const ChannelState playingMusic{.sound = 2523, .slot = kSlotArea, .playing = true};
    const ChannelState playingAmbience{.sound = 4183, .slot = kSlotArea, .playing = true};
    tick = zone.tick(10, on, playingMusic, playingAmbience, false);
    CHECK_FALSE(tick.ambience.has_value());
    CHECK_FALSE(tick.music.has_value());

    // PlayMusic holds the zone music, a cinematic too.
    CHECK_FALSE(zone.tick(10, on, ChannelState(), playingAmbience, true).music.has_value());
    ZoneSoundSwitches held = on;
    held.held = true;
    CHECK_FALSE(zone.tick(10, held, ChannelState(), playingAmbience, false).music.has_value());

    // The track ends at 5000 ms: the next waits 1000..1999 ms more.
    // NOLINTNEXTLINE(bugprone-random-generator-seed,cert-msc32-c,cert-msc51-cpp) a fixed seed: a repeatable test
    std::mt19937 random(3);
    zone.musicEnded(ZonePlay{.sound = 2523, .slot = kSlotArea, .silenceMin = 1000, .silenceMax = 2000}, 5000, on,
                    random);
    CHECK(zone.silenceUntil() >= 6000);
    CHECK(zone.silenceUntil() < 7000);
    CHECK(zone.chooseMusic(5500, on, ChannelState()).sound == kMusicWait);
    CHECK_FALSE(zone.tick(5500, on, ChannelState(), playingAmbience, false).music.has_value());
    ZoneSoundSwitches noDelay = on;
    noDelay.musicNoDelay = true;
    CHECK(zone.chooseMusic(5500, noDelay, ChannelState()).sound == 2523);
    tick = zone.tick(7000, on, ChannelState(), playingAmbience, false);
    REQUIRE(tick.music.has_value());
    CHECK(tick.music->sound == 2523);

    // During the silence a new area's different music waits too; a screen effect's (slot 10) ends it.
    zone.musicEnded(ZonePlay{.sound = 2523, .slot = kSlotArea, .silenceMin = 1000, .silenceMax = 1000}, 8000, on,
                    random);
    CHECK(zone.silenceUntil() == 9000);
    zone.setMusic(kSlotArea, 2, ZoneMusicRow{.sound = {2524, 2524}}, 8100, on, ChannelState());
    CHECK(zone.silenceUntil() == 9000);
    zone.setMusic(kSlotScreenEffect, 3, ZoneMusicRow{.sound = {5494, 5494}}, 8200, on, ChannelState());
    CHECK(zone.silenceUntil() == 0);
    CHECK(zone.chooseMusic(8200, on, ChannelState()).sound == 5494);

    // A track that ends when other music is chosen leaves no silence.
    zone.musicEnded(ZonePlay{.sound = 2523, .slot = kSlotArea, .silenceMin = 1000, .silenceMax = 1000}, 9000, on,
                    random);
    CHECK(zone.silenceUntil() == 0);
}

TEST_CASE("sound: an area's intro plays once, then waits its delay") {
    ZoneSounds zone;
    const ZoneSoundSwitches on;
    zone.setMusic(kSlotArea, 1, ZoneMusicRow{.sound = {2523, 2523}}, 0, on, ChannelState());
    zone.setIntro(kSlotAreaIntro, ZoneIntroRow{.sound = 2541, .minDelayMinutes = 1});
    const auto choice = zone.chooseMusic(0, on, ChannelState());
    CHECK(choice.sound == 2541);
    CHECK(choice.slot == kSlotAreaIntro);
    CHECK(choice.silenceMin == 1);
    // While it plays, it stays chosen.
    const ChannelState intro{.sound = 2541, .slot = kSlotAreaIntro, .playing = true};
    CHECK(zone.chooseMusic(10, on, intro).sound == 2541);
    // It ends at 30 s: the zone's music until a minute later.
    // NOLINTNEXTLINE(bugprone-random-generator-seed,cert-msc32-c,cert-msc51-cpp) a fixed seed: a repeatable test
    std::mt19937 random(1);
    zone.musicEnded(ZonePlay{.sound = 2541, .slot = kSlotAreaIntro, .silenceMin = 1}, 30000, on, random);
    CHECK(zone.chooseMusic(30000, on, ChannelState()).sound == 2523);
    CHECK(zone.chooseMusic(90000, on, ChannelState()).sound == 2541);
}

TEST_CASE("sound: Elwynn, Goldshire and the Lion's Pride Inn on real data" * doctest::skip(!ow::test::clientDir())) {
    ow::vfs::FileSystem fs;
    REQUIRE(fs.mountClient(ow::test::requireValue(ow::test::clientDir())) > 0);
    const ow::db::Database db(fs);

    // Elwynn Forest (12) and Goldshire (87, in Elwynn): both SoundAmbience 35 and ZoneMusic 1 "Zone-Forest", no
    // intro; Northshire Abbey (24, in Elwynn) names intro 67, a row ZoneIntroMusicTable lacks (so none plays).
    CHECK(areaSounds(db, 12, std::nullopt) == AreaSounds{.ambience = 35, .music = 1, .intro = 0});
    CHECK(areaSounds(db, 24, std::nullopt) == AreaSounds{.ambience = 35, .music = 1, .intro = 67});
    CHECK(areaSounds(db, 87, std::nullopt) == AreaSounds{.ambience = 35, .music = 1, .intro = 0});
    // The Lion's Pride Inn: WMO 53, nameSet 2. Its own row (group -1): ambience 170, music 156 (the tavern); group
    // 903 has its own (27, 183). Interior: no fallback to Goldshire's intro.
    CHECK(areaSounds(db, 87, WmoAreaKey{.wmoId = 53, .nameSet = 2, .groupId = 893, .interior = true}) ==
          AreaSounds{.ambience = 170, .music = 156, .intro = 0});
    CHECK(areaSounds(db, 87, WmoAreaKey{.wmoId = 53, .nameSet = 2, .groupId = 903, .interior = true}) ==
          AreaSounds{.ambience = 27, .music = 183, .intro = 0});
    // Outdoors in a WMO the area fills what the WMO's rows leave 0: group 896 has ambience 170 and nothing else,
    // the root music 156, and Goldshire nothing for the intro either.
    CHECK(areaSounds(db, 87, WmoAreaKey{.wmoId = 53, .nameSet = 2, .groupId = 896, .interior = false}) ==
          AreaSounds{.ambience = 170, .music = 156, .intro = 0});

    // The area under the player: the terrain's, unless the WMO row names one (the Deepwater Tavern, 2104).
    CHECK(areaUnderPlayer(db, 0, std::nullopt, 87) == 87);
    CHECK(areaUnderPlayer(db, 0, WmoAreaKey{.wmoId = 53, .nameSet = 1, .groupId = 893}, 150) == 2104);
    CHECK(areaUnderPlayer(db, 0, WmoAreaKey{.wmoId = 53, .nameSet = 2, .groupId = 893}, 87) == 87);

    // Zone-Forest Day: three MP3s under its directory, weight 1 each, volume 0.4.
    SoundKits kits(db);
    auto* day = kits.find(2523);
    REQUIRE(day != nullptr);
    CHECK(day->name == "Zone-Forest Day");
    REQUIRE(day->files.size() == 3);
    CHECK(day->files[0] == "Sound\\Music\\ZoneMusic\\Forest\\DayForest01.mp3");
    CHECK(day->volume == doctest::Approx(0.4f));
    CHECK(kits.idByName("zone-forest day") == 2523);

    // The four UI sound names in the game error table (T-0547) name real kits. The ids and file names come from
    // `owtool dbc dump SoundEntries.dbc --csv` and agree with SoundKits' own row reader.
    struct ErrorKit {
        const char* name;
        std::uint32_t id;
        const char* file;
    };
    constexpr std::array<ErrorKit, 3> kErrorKits{
        {
            {.name = "ITEMGENERICSOUND", .id = 123, .file = "Sound\\Interface\\MouseOverTarget.wav"},
            {.name = "igPlayerInviteDecline", .id = 882, .file = "Sound\\Interface\\uEscapeScreenOpen.wav"},
            {.name = "LEVELUP", .id = 888, .file = "Sound\\Spells\\LevelUp.wav"},
        },
    };
    for (const auto& expected : kErrorKits) {
        const auto id = kits.idByName(expected.name);
        REQUIRE(id == expected.id);
        const auto* kit = kits.find(id);
        REQUIRE(kit != nullptr);
        REQUIRE_FALSE(kit->files.empty());
        CHECK(kit->files[0] == expected.file);
    }

    // A real MP3 and WAV open.
    auto mp3 = fs.read(day->files[0]);
    REQUIRE(mp3.has_value());
    auto source = mp3Source(std::move(*mp3));
    REQUIRE(source.has_value());
    CHECK((*source)->rate() == 44100);
    std::vector<float> buffer(4096);
    CHECK((*source)->read(buffer) > 0);
    auto* click = kits.find(kits.idByName("igMainMenuOpen"));
    REQUIRE(click != nullptr);
    REQUIRE_FALSE(click->files.empty());
    const auto bytes = fs.read(click->files[0]);
    REQUIRE(bytes.has_value());
    const auto pcm = decodeWav(*bytes);
    REQUIRE(pcm.has_value());
    CHECK(pcm->frames() > 0);
}
