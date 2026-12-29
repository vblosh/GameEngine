#include "Wav.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <limits>
#include <mutex>
#include <numbers>
#include <optional>
#include <span>
#include <thread>

namespace ge {
namespace {

constexpr unsigned outputRate = 48000;
constexpr float soundRadius = 32.0f;
constexpr size_t bufferCount = 3;
constexpr size_t bufferFrames = outputRate / 60;

struct Voice {
    std::shared_ptr<const audio::Sample> sample;
    std::optional<Vec> position;
    double cursor = 0;
    float volume = 1;
    int handle = 0;
    bool loop = false;
};

struct OutputBuffer {
    WAVEHDR header{};
    std::array<int16_t, bufferFrames * 2> pcm{};
};

} // namespace

struct Audio::Impl {
    struct Device;

    Path root;
    std::map<Path, std::shared_ptr<const audio::Sample>> samples;
    std::vector<Voice> voices;
    Vec listenerPosition;
    Vec listenerRight{0, 1, 0};
    int nextHandle = 1;
    bool headless = true;
    std::mutex mutex;
    std::unique_ptr<Device> device;

    void render(std::span<float> output) {
        std::fill(output.begin(), output.end(), 0.0f);
        std::lock_guard lock(mutex);
        const size_t frames = output.size() / 2;
        for (auto& voice : voices) {
            const auto& sound = *voice.sample;
            const double step = double(sound.rate) / outputRate;
            const size_t end = sound.frames();
            float left = voice.volume;
            float right = voice.volume;
            if (voice.position) {
                const Vec offset = *voice.position - listenerPosition;
                const float distance = offset.length();
                const float gain = voice.volume * std::clamp(1.0f - distance / soundRadius, 0.0f, 1.0f);
                const float pan = distance > 0.0001f && gain > 0
                    ? std::clamp(offset.dot(listenerRight) / distance, -1.0f, 1.0f) : 0.0f;
                left = gain * (1.0f - pan) * 0.5f;
                right = gain * (1.0f + pan) * 0.5f;
            }

            for (size_t frame = 0; frame < frames && voice.cursor < end; ++frame) {
                const auto first = static_cast<size_t>(voice.cursor);
                const auto second = first + 1 < end ? first + 1 : (voice.loop ? 0 : first);
                const float fraction = static_cast<float>(voice.cursor - first);
                const float* current = sound.pcm.data() + first * sound.channels;
                const float* next = sound.pcm.data() + second * sound.channels;
                const auto rightChannel = sound.channels - 1;
                output[frame * 2] += left * std::lerp(current[0], next[0], fraction);
                output[frame * 2 + 1] += right * std::lerp(current[rightChannel], next[rightChannel], fraction);

                voice.cursor += step;
                if (voice.loop && voice.cursor >= end)
                    voice.cursor = std::fmod(voice.cursor, double(end));
            }
        }
        std::erase_if(voices, [](const Voice& voice) { return voice.cursor >= voice.sample->frames(); });
        for (float& sample : output)
            sample = std::clamp(sample, -1.0f, 1.0f);
    }

    int allocateHandle() {
        int handle;
        do {
            handle = nextHandle;
            nextHandle = nextHandle == std::numeric_limits<int>::max() ? 1 : nextHandle + 1;
        } while (std::ranges::any_of(voices, [handle](const Voice& voice) { return voice.handle == handle; }));
        return handle;
    }
};

struct Audio::Impl::Device {
    explicit Device(Impl& mixer) : mixer(mixer) {}

    ~Device() {
        if (worker.joinable()) {
            SetEvent(stop);
            worker.join();
        }
        if (output) {
            waveOutReset(output);
            for (auto& buffer : buffers) {
                if (buffer.header.dwFlags & WHDR_PREPARED)
                    waveOutUnprepareHeader(output, &buffer.header, sizeof(WAVEHDR));
            }
            waveOutClose(output);
        }
        if (wake)
            CloseHandle(wake);
        if (stop)
            CloseHandle(stop);
    }

    bool start() {
        wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!wake || !stop)
            return false;

        WAVEFORMATEX format{};
        format.wFormatTag = WAVE_FORMAT_PCM;
        format.nChannels = 2;
        format.nSamplesPerSec = outputRate;
        format.wBitsPerSample = 16;
        format.nBlockAlign = format.nChannels * sizeof(int16_t);
        format.nAvgBytesPerSec = outputRate * format.nBlockAlign;
        if (waveOutOpen(&output, WAVE_MAPPER, &format, reinterpret_cast<DWORD_PTR>(wake), 0,
                        CALLBACK_EVENT) != MMSYSERR_NOERROR)
            return false;

        for (auto& buffer : buffers) {
            buffer.header.lpData = reinterpret_cast<char*>(buffer.pcm.data());
            buffer.header.dwBufferLength = static_cast<DWORD>(buffer.pcm.size() * sizeof(int16_t));
            if (waveOutPrepareHeader(output, &buffer.header, sizeof(WAVEHDR)) != MMSYSERR_NOERROR ||
                waveOutWrite(output, &buffer.header, sizeof(WAVEHDR)) != MMSYSERR_NOERROR)
                return false;
        }

        active = true;
        worker = std::thread([this] {
            pump();
            std::lock_guard lock(mixer.mutex);
            active = false;
            mixer.voices.clear();
        });
        return true;
    }

    void pump() {
        std::array<float, bufferFrames * 2> scratch;
        size_t next = 0;
        const HANDLE events[]{stop, wake};
        for (;;) {
            const DWORD event = WaitForMultipleObjects(2, events, FALSE, 25);
            if (event == WAIT_OBJECT_0 || event == WAIT_FAILED)
                break;

            for (size_t checked = 0; checked < buffers.size(); ++checked) {
                auto& buffer = buffers[next];
                if (!(buffer.header.dwFlags & WHDR_DONE))
                    break;
                mixer.render(scratch);
                std::ranges::transform(scratch, buffer.pcm.begin(), [](float sample) {
                    return static_cast<int16_t>(std::lround(sample * (sample < 0 ? 32768.0f : 32767.0f)));
                });
                if (waveOutWrite(output, &buffer.header, sizeof(WAVEHDR)) != MMSYSERR_NOERROR)
                    return;
                next = (next + 1) % buffers.size();
            }
        }
    }

    Impl& mixer;
    bool active = false; // Guarded by the mixer mutex after the worker starts.
    HWAVEOUT output = nullptr;
    HANDLE wake = nullptr;
    HANDLE stop = nullptr;
    std::array<OutputBuffer, bufferCount> buffers;
    std::thread worker;
};

Audio::Audio() : p(std::make_unique<Impl>()) {}
Audio::~Audio() = default;

void Audio::open(const Path& root, bool headless) {
    p->device.reset();
    p->root = root;
    p->headless = headless;
    p->voices.clear();
    p->samples.clear();
    p->listenerPosition = {};
    p->listenerRight = {0, 1, 0};

    if (!headless) {
        auto device = std::make_unique<Impl::Device>(*p);
        if (device->start())
            p->device = std::move(device);
    }
}

int Audio::play(const std::string& file, float volume, bool loop, const Vec* position) {
    const Path path = (p->root / Path(std::u8string(file.begin(), file.end()))).lexically_normal();
    auto sample = p->samples.find(path);
    if (sample == p->samples.end()) {
        auto decoded = std::make_shared<const audio::Sample>(audio::loadWav(path));
        sample = p->samples.emplace(path, std::move(decoded)).first;
    }

    Voice voice;
    voice.sample = sample->second;
    voice.volume = std::isfinite(volume) ? std::clamp(volume, 0.0f, 1.0f) : 0.0f;
    voice.loop = loop;
    if (position && std::isfinite(position->x) && std::isfinite(position->y) && std::isfinite(position->z))
        voice.position = *position;
    std::lock_guard lock(p->mutex);
    if (!p->headless && (!p->device || !p->device->active))
        return 0;
    const int handle = voice.handle = p->allocateHandle();
    p->voices.push_back(std::move(voice));
    return handle;
}

void Audio::stop(int handle) {
    std::lock_guard lock(p->mutex);
    std::erase_if(p->voices, [handle](const Voice& voice) { return handle == 0 || voice.handle == handle; });
}

void Audio::listener(Vec position, float yaw) {
    if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
        !std::isfinite(position.z) || !std::isfinite(yaw))
        return;
    const float radians = yaw * (std::numbers::pi_v<float> / 180.0f);
    std::lock_guard lock(p->mutex);
    p->listenerPosition = position;
    p->listenerRight = {-std::sin(radians), std::cos(radians), 0};
}

std::vector<float> Audio::mix(unsigned frames) {
    std::vector<float> output(size_t(frames) * 2);
    p->render(output);
    return output;
}

} // namespace ge
