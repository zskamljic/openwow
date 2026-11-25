#pragma once

// The mixer (T-0127): every playing sound is a voice, mixed into one stereo float stream at kOutputRate. It stands
// in for the client's FMOD setup (SoundInterface2.cpp): a voice belongs to one of the client's sound categories
// (the names at 0x009F2010, which are FMOD channel groups), and a category's volume comes from its CVar
// (Sound_SFXVolume 0x004D0E80 sets "SFX", Sound_MusicVolume 0x004D0EB0 "MUSIC" and "SCRIPTMUSIC",
// Sound_AmbienceVolume 0x004D0EF0 "AMBIENCE"; the others stay 1), all under Sound_MasterVolume (0x004D0E60).
// A voice fades in and out linearly over the seconds its player gives (FMOD's fades as SoundInterface2 sets them,
// 0x008785F0 / 0x00878610), and resamples its source linearly to the output rate.
//
// Thread safety: every member may be called from any thread; mix() runs on the audio device's thread and the
// others on the game's, under one lock. mix() allocates nothing.

#include "ow/sound/source.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

namespace ow::sound {

inline constexpr std::uint32_t kOutputRate = 44100;

// The client's sound categories (0x009F2010, stride 0x20; the per-kit categories 7..17 there are all "SFX").
enum class Category : std::uint8_t { Sfx, Music, Ambience, Cinematic, ScriptSound, ScriptMusic, RacialCinematic };
inline constexpr std::size_t kCategoryCount = 7;

// A voice's handle; 0 is none.
struct VoiceId {
    std::uint32_t value = 0;
    friend bool operator==(VoiceId, VoiceId) = default;
    explicit operator bool() const noexcept { return value != 0; }
};

struct VoiceParams {
    Category category = Category::Sfx;
    float volume = 1.0f; // the kit's volume (SoundEntries +0x60)
    float fadeIn = 0.0f; // seconds, 0 for none
    bool loop = false;
};

class Mixer {
public:
    Mixer();

    VoiceId play(std::unique_ptr<Source> source, const VoiceParams& params);
    // Fades the voice out over `seconds` and drops it (at once for 0 or less).
    void stop(VoiceId voice, float seconds);
    // Fades a fading-out voice back in over `seconds` (the client resuming the channel it was leaving, 0x004C7140).
    void resume(VoiceId voice, float seconds);
    // Stops every voice of the category (StopAllSFX and friends).
    void stopCategory(Category category, float seconds);
    // Playing: started and neither ended nor stopped. A voice fading out after stop() is not playing.
    [[nodiscard]] bool playing(VoiceId voice) const;
    // Present: still being heard (playing, or fading out).
    [[nodiscard]] bool audible(VoiceId voice) const;
    [[nodiscard]] std::size_t voiceCount() const;

    void setMasterVolume(float volume);
    void setCategoryVolume(Category category, float volume);

    // Mixes the next out.size() / 2 stereo frames into `out` (overwriting it).
    void mix(std::span<float> out);

private:
    struct Voice {
        VoiceId id;
        std::unique_ptr<Source> source;
        Category category = Category::Sfx;
        float volume = 1.0f;
        bool loop = false;
        float fade = 1.0f;     // 0..1
        float fadeStep = 0.0f; // per output frame; < 0 fading out
        bool stopping = false; // dropped when the fade reaches 0
        bool ended = false;    // the source ran out
        double step = 1.0;     // source frames per output frame
        double frac = 0.0;
        std::array<float, 2> current{};
        std::array<float, 2> next{};
        std::vector<float> buffer; // decoded source frames, interleaved at the source's channel count
        std::size_t bufferFrames = 0;
        std::size_t bufferAt = 0;
        bool primed = false;
    };
    static bool nextFrame(Voice& v, std::array<float, 2>& out);
    static void mixVoice(Voice& v, std::span<float> out, float gain);
    Voice* find(VoiceId id);
    [[nodiscard]] const Voice* find(VoiceId id) const;

    mutable std::mutex m_mutex;
    std::vector<Voice> m_voices;
    std::uint32_t m_nextId = 1;
    float m_master = 1.0f;
    std::array<float, kCategoryCount> m_categoryVolume{};
};

} // namespace ow::sound
