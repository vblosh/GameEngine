#pragma once

#include "Engine.hpp"

namespace ge::audio {

struct Sample {
    unsigned rate = 0;
    unsigned channels = 0;
    std::vector<float> pcm;

    size_t frames() const { return pcm.size() / channels; }
};

Sample loadWav(const Path& file);

} // namespace ge::audio
