#include "Engine.hpp"

#include <chrono>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {

using ge::Audio;
using ge::Path;

void check(bool condition, std::string_view message) {
    if (!condition)
        throw std::runtime_error(std::string(message));
}

void near(float actual, float expected, std::string_view label) {
    if (!(std::abs(actual - expected) <= 0.0001f))
        throw std::runtime_error(std::string(label) + " expected " + std::to_string(expected) +
                                 ", got " + std::to_string(actual));
}

void little(std::string& bytes, uint32_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i)
        bytes.push_back(static_cast<char>((value >> (i * 8)) & 0xFF));
}

std::string wave(unsigned channels, unsigned rate, unsigned bits,
                 std::initializer_list<uint32_t> samples, unsigned encoding = 1) {
    unsigned width = bits / 8;
    std::string chunks = "WAVEJUNK";
    little(chunks, 1, 4);
    chunks.append("x\0", 2);
    chunks += "fmt ";
    little(chunks, 16, 4);
    little(chunks, encoding, 2);
    little(chunks, channels, 2);
    little(chunks, rate, 4);
    little(chunks, rate * channels * width, 4);
    little(chunks, channels * width, 2);
    little(chunks, bits, 2);
    chunks += "data";
    little(chunks, static_cast<uint32_t>(samples.size()) * width, 4);
    for (auto sample : samples)
        little(chunks, sample, width);
    if (chunks.size() % 2)
        chunks.push_back(0);
    std::string result = "RIFF";
    little(result, static_cast<uint32_t>(chunks.size()), 4);
    return result + chunks;
}

struct Fixtures {
    Path root = std::filesystem::temp_directory_path() / ("standalone-audio-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

    Fixtures() {
        check(std::filesystem::create_directory(root), "Could not create fixture directory");
    }

    ~Fixtures() {
        std::error_code error;
        std::filesystem::remove_all(root, error);
    }

    void write(std::string_view name, const std::string& bytes) const {
        std::ofstream file(root / Path(std::u8string(name.begin(), name.end())), std::ios::binary);
        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        check(static_cast<bool>(file), "Could not write WAV fixture");
    }
};

void reject(Audio& audio, const std::string& file) {
    try {
        audio.play(file);
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error("Accepted invalid WAV: " + file);
}

} // namespace

int main() try {
    Fixtures files;
    files.write("mono.wav", wave(1, 48000, 16, {0x4000, 0xC000}));
    files.write("stereo.wav", wave(2, 24000, 8, {192, 64, 128, 224}));
    const std::string pcm24File = "r\xC3\xA9" "sonance.wav";
    files.write(pcm24File, wave(1, 48000, 24, {0x800000, 0x400000}));
    files.write("compressed.wav", wave(1, 48000, 16, {0x4000}, 6));
    auto truncated = wave(1, 48000, 16, {0x4000});
    truncated.pop_back();
    files.write("truncated.wav", truncated);

    Audio audio;
    audio.open(files.root, true);
    reject(audio, "missing.wav");
    reject(audio, "compressed.wav");
    reject(audio, "truncated.wav");

    check(audio.play("mono.wav", 0.5f) > 0, "Invalid voice handle");
    auto pcm = audio.mix(3);
    check(pcm.size() == 6, "Mixer must return stereo PCM");
    near(pcm[0], 0.25f, "Mono left");
    near(pcm[1], 0.25f, "Mono right");
    near(pcm[2], -0.25f, "Second frame");
    near(pcm[4], 0, "One-shot completion");

    audio.play(pcm24File);
    pcm = audio.mix(2);
    near(pcm[0], -1, "24-bit signed minimum");
    near(pcm[2], 0.5f, "24-bit positive PCM");

    audio.play("stereo.wav");
    pcm = audio.mix(5);
    near(pcm[0], 0.5f, "Stereo left");
    near(pcm[1], -0.5f, "Stereo right");
    near(pcm[2], 0.25f, "Resampled left");
    near(pcm[3], 0.125f, "Resampled right");
    near(pcm[9], 0, "Resampled one-shot completion");

    int handle = audio.play("mono.wav", 1, true);
    pcm = audio.mix(4);
    near(pcm[4], 0.5f, "Loop restarts");
    near(pcm[6], -0.5f, "Loop advances");
    audio.stop(handle);
    near(audio.mix(1)[0], 0, "Voice stop");

    ge::Vec source{0, 2, 0};
    audio.listener({}, 0);
    audio.play("mono.wav", 1, true, &source);
    pcm = audio.mix(2);
    near(pcm[0], 0, "Source on listener's right");
    check(pcm[1] > 0 && pcm[1] < 0.5f, "Spatial sound must attenuate");
    float right = pcm[1];
    audio.listener({}, 180);
    pcm = audio.mix(2);
    near(pcm[0], right, "Rotated listener's left");
    near(pcm[1], 0, "Rotated listener's right");
    audio.stop(0);
    near(audio.mix(1)[0], 0, "Stop all");

    audio.play("mono.wav");
    audio.play("mono.wav");
    audio.play("mono.wav");
    near(audio.mix(1)[0], 1, "Clipping");
    audio.open(files.root, true);
    near(audio.mix(1)[0], 0, "Reopen resets active voices");
    std::cout << "WAV decoding and headless audio mixing passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
