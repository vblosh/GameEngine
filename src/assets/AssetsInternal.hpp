#pragma once

#include "Engine.hpp"

#include <span>

namespace ge::assets {
Image decodeImage(std::span<const uint8_t> bytes);
}
