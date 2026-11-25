/// @file source.cpp
/// WAV parsing and the two Source kinds (source.hpp).

#include "ow/sound/source.hpp"

#include "ow/core/bytes.hpp"

#include <dr_mp3.h>

#include <algorithm>
#include <cstring>
#include <format>
#include <string_view>

namespace ow::sound {
namespace {

constexpr std::uint16_t kFormatPcm = 1;
constexpr std::uint16_t kFormatExtensible = 0xFFFE;

constexpr std::uint32_t fourcc(std::string_view s) {
    return static_cast<std::uint32_t>(s[0]) | static_cast<std::uint32_t>(s[1]) << 8 |
           static_cast<std::uint32_t>(s[2]) << 16 | static_cast<std::uint32_t>(s[3]) << 24;
}

class PcmSource final : public Source {
public:
    explicit PcmSource(std::shared_ptr<const Pcm> pcm) : m_pcm(std::move(pcm)) {}
    [[nodiscard]] std::uint32_t rate() const noexcept override { return m_pcm->rate; }
    [[nodiscard]] std::uint32_t channels() const noexcept override { return m_pcm->channels; }
    std::size_t read(std::span<float> out) override {
        const std::size_t ch = m_pcm->channels;
        const std::size_t frames = std::min(out.size() / ch, m_pcm->frames() - m_frame);
        const auto in = std::span(m_pcm->samples).subspan(m_frame * ch, frames * ch);
        for (std::size_t i = 0; i < in.size(); ++i) {
            out[i] = static_cast<float>(in[i]) * (1.0f / 32768.0f);
        }
        m_frame += frames;
        return frames;
    }
    bool rewind() override {
        m_frame = 0;
        return true;
    }

private:
    std::shared_ptr<const Pcm> m_pcm;
    std::size_t m_frame = 0;
};

class Mp3Source final : public Source {
public:
    // dr_mp3 keeps a pointer to the bytes, so they live here and never move.
    explicit Mp3Source(std::vector<std::uint8_t> bytes) : m_bytes(std::move(bytes)) {}
    ~Mp3Source() override {
        if (m_open) {
            drmp3_uninit(&m_mp3);
        }
    }
    Mp3Source(const Mp3Source&) = delete;
    Mp3Source& operator=(const Mp3Source&) = delete;
    Mp3Source(Mp3Source&&) = delete;
    Mp3Source& operator=(Mp3Source&&) = delete;

    bool open() {
        m_open = drmp3_init_memory(&m_mp3, m_bytes.data(), m_bytes.size(), nullptr) == DRMP3_TRUE;
        return m_open && m_mp3.channels > 0 && m_mp3.sampleRate > 0;
    }
    [[nodiscard]] std::uint32_t rate() const noexcept override { return m_mp3.sampleRate; }
    [[nodiscard]] std::uint32_t channels() const noexcept override { return m_mp3.channels; }
    std::size_t read(std::span<float> out) override {
        return static_cast<std::size_t>(drmp3_read_pcm_frames_f32(&m_mp3, out.size() / m_mp3.channels, out.data()));
    }
    bool rewind() override { return drmp3_seek_to_pcm_frame(&m_mp3, 0) == DRMP3_TRUE; }

private:
    std::vector<std::uint8_t> m_bytes;
    drmp3 m_mp3{};
    bool m_open = false;
};

} // namespace

std::expected<Pcm, std::string> decodeWav(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 12 || core::readAt<std::uint32_t>(bytes, 0) != fourcc("RIFF") ||
        core::readAt<std::uint32_t>(bytes, 8) != fourcc("WAVE")) {
        return std::unexpected("not a RIFF WAVE file");
    }
    std::uint16_t format = 0;
    std::uint16_t channels = 0;
    std::uint16_t bits = 0;
    std::uint32_t rate = 0;
    std::span<const std::uint8_t> data;
    bool sawFormat = false;
    bool sawData = false;
    for (std::size_t at = 12; at + 8 <= bytes.size();) {
        const auto id = core::readAt<std::uint32_t>(bytes, at);
        const std::size_t size = core::readAt<std::uint32_t>(bytes, at + 4);
        const std::size_t body = at + 8;
        const std::size_t have = std::min(size, bytes.size() - body); // a truncated last chunk keeps what is there
        if (id == fourcc("fmt ") && have >= 16) {
            format = core::readAt<std::uint16_t>(bytes, body);
            channels = core::readAt<std::uint16_t>(bytes, body + 2);
            rate = core::readAt<std::uint32_t>(bytes, body + 4);
            bits = core::readAt<std::uint16_t>(bytes, body + 14);
            if (format == kFormatExtensible && have >= 26) {
                format = core::readAt<std::uint16_t>(bytes, body + 24); // the sub-format GUID's first word
            }
            sawFormat = true;
        } else if (id == fourcc("data")) {
            data = bytes.subspan(body, have);
            sawData = true;
        }
        at = body + size + (size & 1); // chunks are word aligned
    }
    if (!sawFormat || !sawData) {
        return std::unexpected(sawFormat ? "no data chunk" : "no fmt chunk");
    }
    if (format != kFormatPcm || (bits != 8 && bits != 16) || channels == 0 || channels > 2 || rate == 0) {
        return std::unexpected(
            std::format("unsupported WAVE format {} ({} bits, {} channels, {} Hz)", format, bits, channels, rate));
    }
    Pcm pcm{.rate = rate, .channels = channels, .samples = {}};
    const std::size_t frameBytes = static_cast<std::size_t>(channels) * (bits / 8);
    const std::size_t frames = data.size() / frameBytes;
    pcm.samples.resize(frames * channels);
    if (bits == 16) {
        std::memcpy(pcm.samples.data(), data.data(), pcm.samples.size() * sizeof(std::int16_t));
    } else {
        for (std::size_t i = 0; i < pcm.samples.size(); ++i) {
            pcm.samples[i] = static_cast<std::int16_t>((static_cast<int>(data[i]) - 128) << 8); // 8-bit is unsigned
        }
    }
    return pcm;
}

std::unique_ptr<Source> pcmSource(std::shared_ptr<const Pcm> pcm) {
    return std::make_unique<PcmSource>(std::move(pcm));
}

std::expected<std::unique_ptr<Source>, std::string> mp3Source(std::vector<std::uint8_t> bytes) {
    auto source = std::make_unique<Mp3Source>(std::move(bytes));
    if (!source->open()) {
        return std::unexpected("dr_mp3 cannot open it");
    }
    return source;
}

} // namespace ow::sound
