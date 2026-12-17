#pragma once

// Assets/ExrReader.h - every channel of an EXR as floats, for the golden-image compare
// (Assets/GoldenCompare.h). Half and float channels convert exactly; uint32 channels convert
// to float (exact below 2^24, which covers the step and ray counts and the hit mask codes).

#include "Assets/GoldenCompare.h"

#include <string>

namespace bhr {

// Channels come back sorted by name. Returns false (and sets error) on any OpenEXR failure.
bool ReadExrChannels(const std::string& path, golden::Image& out, std::string* error = nullptr);

} // namespace bhr
