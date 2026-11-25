/// @file mixer.cpp
/// The voice mixer (mixer.hpp).

#include "ow/sound/mixer.hpp"

#include <algorithm>

namespace ow::sound {
namespace {

constexpr std::size_t kBufferFrames = 1024;

float fadeStepFor(float seconds) { return 1.0f / (seconds * static_cast<float>(kOutputRate)); }

} // namespace

Mixer::Mixer() { m_categoryVolume.fill(1.0f); }

VoiceId Mixer::play(std::unique_ptr<Source> source, const VoiceParams& params) {
    if (source == nullptr || source->channels() == 0 || source->rate() == 0) {
        return {};
    }
    Voice v;
    v.category = params.category;
    v.volume = params.volume;
    v.loop = params.loop;
    if (params.fadeIn > 0.0f) {
        v.fade = 0.0f;
        v.fadeStep = fadeStepFor(params.fadeIn);
    }
    v.step = static_cast<double>(source->rate()) / kOutputRate;
    v.buffer.resize(kBufferFrames * source->channels());
    v.source = std::move(source);
    const std::scoped_lock lock(m_mutex);
    v.id = VoiceId{m_nextId++};
    if (m_nextId == 0) {
        m_nextId = 1;
    }
    const VoiceId id = v.id;
    m_voices.push_back(std::move(v));
    return id;
}

Mixer::Voice* Mixer::find(VoiceId id) {
    const auto it = std::ranges::find(m_voices, id, &Voice::id);
    return it == m_voices.end() ? nullptr : &*it;
}

const Mixer::Voice* Mixer::find(VoiceId id) const {
    const auto it = std::ranges::find(m_voices, id, &Voice::id);
    return it == m_voices.end() ? nullptr : &*it;
}

void Mixer::stop(VoiceId voice, float seconds) {
    const std::scoped_lock lock(m_mutex);
    if (auto* v = find(voice)) {
        v->stopping = true;
        v->fadeStep = seconds > 0.0f ? -fadeStepFor(seconds) : -1.0f;
    }
}

void Mixer::resume(VoiceId voice, float seconds) {
    const std::scoped_lock lock(m_mutex);
    if (auto* v = find(voice); v != nullptr && !v->ended) {
        v->stopping = false;
        v->fadeStep = seconds > 0.0f ? fadeStepFor(seconds) : 1.0f;
    }
}

void Mixer::stopCategory(Category category, float seconds) {
    const std::scoped_lock lock(m_mutex);
    for (auto& v : m_voices) {
        if (v.category == category) {
            v.stopping = true;
            v.fadeStep = seconds > 0.0f ? -fadeStepFor(seconds) : -1.0f;
        }
    }
}

bool Mixer::playing(VoiceId voice) const {
    const std::scoped_lock lock(m_mutex);
    const auto* v = find(voice);
    return v != nullptr && !v->stopping && !v->ended;
}

bool Mixer::audible(VoiceId voice) const {
    const std::scoped_lock lock(m_mutex);
    return find(voice) != nullptr;
}

std::size_t Mixer::voiceCount() const {
    const std::scoped_lock lock(m_mutex);
    return m_voices.size();
}

void Mixer::setMasterVolume(float volume) {
    const std::scoped_lock lock(m_mutex);
    m_master = std::clamp(volume, 0.0f, 1.0f);
}

void Mixer::setCategoryVolume(Category category, float volume) {
    const std::scoped_lock lock(m_mutex);
    m_categoryVolume[static_cast<std::size_t>(category)] = std::clamp(volume, 0.0f, 1.0f);
}

// The source's next frame as stereo (mono doubled, channels past two dropped); false at its end, after a loop
// could not start over.
bool Mixer::nextFrame(Voice& v, std::array<float, 2>& out) {
    const std::size_t channels = v.source->channels();
    if (v.bufferAt >= v.bufferFrames) {
        v.bufferFrames = v.source->read(v.buffer);
        v.bufferAt = 0;
        if (v.bufferFrames == 0 && v.loop && v.source->rewind()) {
            v.bufferFrames = v.source->read(v.buffer);
        }
        if (v.bufferFrames == 0) {
            return false;
        }
    }
    const float* f = v.buffer.data() + (v.bufferAt * channels);
    out = {f[0], channels > 1 ? f[1] : f[0]};
    ++v.bufferAt;
    return true;
}

void Mixer::mix(std::span<float> out) {
    std::ranges::fill(out, 0.0f);
    const std::size_t frames = out.size() / 2;
    const std::scoped_lock lock(m_mutex);
    for (auto& v : m_voices) {
        if (!v.primed) {
            v.primed = true;
            if (!nextFrame(v, v.current) || !nextFrame(v, v.next)) {
                v.next = {};
            }
        }
        const float gain = v.volume * m_master * m_categoryVolume[static_cast<std::size_t>(v.category)];
        for (std::size_t i = 0; i < frames && !v.ended; ++i) {
            if (v.fadeStep != 0.0f) {
                v.fade = std::clamp(v.fade + v.fadeStep, 0.0f, 1.0f);
                if (v.fade == 1.0f && v.fadeStep > 0.0f) {
                    v.fadeStep = 0.0f;
                } else if (v.fade == 0.0f && v.fadeStep < 0.0f) {
                    v.ended = true; // only a stop fades to silence
                    break;
                }
            }
            const auto t = static_cast<float>(v.frac);
            const float g = gain * v.fade;
            out[(i * 2)] += (v.current[0] + ((v.next[0] - v.current[0]) * t)) * g;
            out[(i * 2) + 1] += (v.current[1] + ((v.next[1] - v.current[1]) * t)) * g;
            v.frac += v.step;
            while (v.frac >= 1.0) {
                v.frac -= 1.0;
                v.current = v.next;
                if (!nextFrame(v, v.next)) {
                    v.ended = true;
                    break;
                }
            }
        }
    }
    std::erase_if(m_voices, [](const Voice& v) { return v.ended; });
}

} // namespace ow::sound
