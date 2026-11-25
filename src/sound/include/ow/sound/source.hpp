#pragma once

// What the mixer plays (T-0127): a stream of interleaved float frames at the source's own rate. A WAV is decoded
// whole into Pcm and played from memory (the client caches small files, Sound_MaxCacheableSizeInBytes); an MP3 is
// decoded as it plays from its compressed bytes (the client streams large files), through dr_mp3
// (third_party/dr_libs, the decoder the user chose 2026-11-25).

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace ow::sound {

// Decoded PCM: 16-bit interleaved samples.
struct Pcm {
    std::uint32_t rate = 0;
    std::uint16_t channels = 0;
    std::vector<std::int16_t> samples; // frames * channels

    [[nodiscard]] std::size_t frames() const noexcept { return channels == 0 ? 0 : samples.size() / channels; }
    [[nodiscard]] std::size_t bytes() const noexcept { return samples.size() * sizeof(std::int16_t); }
};

// A RIFF WAVE file's PCM (format tag 1, or 0xFFFE with a PCM sub-format; 8 or 16 bits; 1 or 2 channels). The
// client's 19,879 WAVs are PCM 16-bit (300 sampled, T-0127); anything else is an error naming what it is.
[[nodiscard]] std::expected<Pcm, std::string> decodeWav(std::span<const std::uint8_t> bytes);

// A stream of frames. read() fills up to out.size() / channels() frames and returns how many it wrote; fewer
// than asked means the end. rewind() starts over (a looping voice); false when it cannot.
class Source {
public:
    virtual ~Source() = default;
    Source() = default;
    Source(const Source&) = delete;
    Source& operator=(const Source&) = delete;
    Source(Source&&) = delete;
    Source& operator=(Source&&) = delete;

    [[nodiscard]] virtual std::uint32_t rate() const noexcept = 0;
    [[nodiscard]] virtual std::uint32_t channels() const noexcept = 0;
    virtual std::size_t read(std::span<float> out) = 0;
    virtual bool rewind() = 0;
};

// Plays a shared decoded WAV.
[[nodiscard]] std::unique_ptr<Source> pcmSource(std::shared_ptr<const Pcm> pcm);

// Decodes an MP3 from its bytes as it plays; an error when dr_mp3 cannot open it.
[[nodiscard]] std::expected<std::unique_ptr<Source>, std::string> mp3Source(std::vector<std::uint8_t> bytes);

} // namespace ow::sound
