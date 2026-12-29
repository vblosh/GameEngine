#include "Wav.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <fstream>
#include <limits>
#include <span>
#include <stdexcept>

namespace ge::audio {
namespace {

uint32_t little(const uint8_t* bytes, unsigned count) {
    uint32_t value = 0;
    for (unsigned index = 0; index < count; ++index)
        value |= uint32_t(bytes[index]) << (index * 8);
    return value;
}

bool tag(const uint8_t* bytes, const char* text) {
    return std::memcmp(bytes, text, 4) == 0;
}

} // namespace

Sample loadWav(const Path& file) {
    const auto fail = [&](const char* reason) {
        return std::runtime_error("WAV " + file.string() + ": " + reason);
    };

    std::ifstream input(file, std::ios::binary | std::ios::ate);
    if (!input)
        throw fail("could not open file");
    const auto length = static_cast<std::streamoff>(input.tellg());
    if (length < 12 || length > int64_t(std::numeric_limits<uint32_t>::max()) + 8)
        throw fail("invalid RIFF file size");
    std::vector<uint8_t> bytes(static_cast<size_t>(length));
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(bytes.data()), length))
        throw fail("could not read file");

    const size_t riffLength = little(bytes.data() + 4, 4);
    if (!tag(bytes.data(), "RIFF") || !tag(bytes.data() + 8, "WAVE") ||
        riffLength < 4 || riffLength > bytes.size() - 8)
        throw fail("invalid or truncated RIFF WAVE header");

    std::span<const uint8_t> format;
    std::span<const uint8_t> data;
    const auto end = riffLength + 8;
    for (size_t cursor = 12; cursor < end;) {
        if (end - cursor < 8)
            throw fail("truncated chunk header");
        const auto* chunk = bytes.data() + cursor;
        const size_t size = little(chunk + 4, 4);
        cursor += 8;
        if (size > end - cursor || (size % 2 && size == end - cursor))
            throw fail("truncated chunk");
        if (tag(chunk, "fmt ") && format.empty())
            format = {bytes.data() + cursor, size};
        if (tag(chunk, "data") && data.empty())
            data = {bytes.data() + cursor, size};
        cursor += size + (size % 2);
    }

    if (format.size() < 16 || data.empty())
        throw fail("missing format or sample data");

    const unsigned encoding = little(format.data(), 2);
    const unsigned channels = little(format.data() + 2, 2);
    const unsigned rate = little(format.data() + 4, 4);
    const unsigned frameBytes = little(format.data() + 12, 2);
    const unsigned bits = little(format.data() + 14, 2);
    const unsigned width = bits / 8;
    const bool linearPcm = encoding == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32);
    const bool floatPcm = encoding == 3 && bits == 32;

    if ((!linearPcm && !floatPcm) || (channels != 1 && channels != 2) ||
        rate == 0 || frameBytes != channels * width || data.size() % frameBytes != 0)
        throw fail("unsupported sample format or incomplete PCM frame");

    Sample sound{rate, channels, {}};
    sound.pcm.resize(data.size() / width);
    for (size_t index = 0; index < sound.pcm.size(); ++index) {
        const uint32_t raw = little(data.data() + index * width, width);
        if (floatPcm) {
            const float value = std::bit_cast<float>(raw);
            if (!std::isfinite(value))
                throw fail("non-finite sample");
            sound.pcm[index] = std::clamp(value, -1.0f, 1.0f);
        } else {
            const auto midpoint = int64_t{1} << (bits - 1);
            const int64_t value = bits == 8 ? int64_t(raw) - midpoint
                : int64_t(raw) - (raw >= midpoint ? midpoint * 2 : 0);
            sound.pcm[index] = static_cast<float>(double(value) / double(midpoint));
        }
    }
    return sound;
}

} // namespace ge::audio
