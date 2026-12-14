#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace bhr {

/// Read a binary file fully. Throws std::runtime_error on failure.
std::vector<uint8_t> ReadBinaryFile(const std::filesystem::path& path);

/// Read a binary file fully. Returns an empty vector if the file does not
/// exist or cannot be read. Never throws.
std::vector<uint8_t> TryReadBinaryFile(const std::filesystem::path& path);

/// Write a binary file. Overwrites any existing file. Throws on failure.
void WriteBinaryFile(const std::filesystem::path& path,
                     const void* data, size_t size);

} // namespace bhr
