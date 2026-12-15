#include "FileIO.h"
#include "Log.h"

#include <fstream>
#include <stdexcept>

namespace bhr {

std::vector<uint8_t> ReadBinaryFile(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::ate | std::ios::binary);
    if (!file.is_open())
    {
        LOG_ERROR("Failed to open file: {}", path.string());
        throw std::runtime_error("Failed to open file: " + path.string());
    }

    auto size = static_cast<size_t>(file.tellg());
    std::vector<uint8_t> buffer(size);
    file.seekg(0);
    file.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(size));
    return buffer;
}

std::vector<uint8_t> TryReadBinaryFile(const std::filesystem::path& path)
{
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec)
        return {};

    std::ifstream file(path, std::ios::ate | std::ios::binary);
    if (!file.is_open())
        return {};

    auto size = static_cast<size_t>(file.tellg());
    if (size == 0)
        return {};

    std::vector<uint8_t> buffer(size);
    file.seekg(0);
    file.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(size));
    if (!file.good() && !file.eof())
        return {};
    return buffer;
}

void WriteBinaryFile(const std::filesystem::path& path,
                     const void* data, size_t size)
{
    // Ensure parent directory exists.
    if (path.has_parent_path())
    {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
    }

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file.is_open())
    {
        LOG_ERROR("Failed to open file for writing: {}", path.string());
        throw std::runtime_error("Failed to open file for writing: " + path.string());
    }
    file.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
    if (!file.good())
    {
        LOG_ERROR("Failed to write file: {}", path.string());
        throw std::runtime_error("Failed to write file: " + path.string());
    }
}

} // namespace bhr
