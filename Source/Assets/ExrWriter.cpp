#include "Assets/ExrWriter.h"

#include <ImfChannelList.h>
#include <ImfFrameBuffer.h>
#include <ImfHeader.h>
#include <ImfInputFile.h>
#include <ImfOutputFile.h>
#include <ImfStringAttribute.h>

#include <exception>

namespace bhr {

bool ReadExrComments(const std::string& path, std::string& comments)
{
    try
    {
        Imf::InputFile file(path.c_str());
        const auto* a = file.header().findTypedAttribute<Imf::StringAttribute>("comments");
        if (!a)
            return false;
        comments = a->value();
        return true;
    }
    catch (const std::exception&)
    {
        return false;
    }
}

bool WriteMultiLayerExr(const std::string& path, uint32_t width, uint32_t height,
                        const std::vector<ExrLayer>& layers, const std::string& metadata)
{
    if (width == 0 || height == 0 || layers.empty())
        return false;

    try
    {
        Imf::Header header(static_cast<int>(width), static_cast<int>(height));
        if (!metadata.empty())
            header.insert("comments", Imf::StringAttribute(metadata));

        // Declare channels. Base layer (empty name) uses R/G/B/A; named layers
        // are prefixed "name." so EXR readers group them as a layer.
        auto prefix = [](const ExrLayer& l) { return l.name.empty() ? std::string() : l.name + "."; };
        for (const ExrLayer& l : layers)
        {
            const std::string p = prefix(l);
            switch (l.format)
            {
            case ExrLayer::Format::RGBA16F:
                header.channels().insert((p + "R").c_str(), Imf::Channel(Imf::HALF));
                header.channels().insert((p + "G").c_str(), Imf::Channel(Imf::HALF));
                header.channels().insert((p + "B").c_str(), Imf::Channel(Imf::HALF));
                header.channels().insert((p + "A").c_str(), Imf::Channel(Imf::HALF));
                break;
            case ExrLayer::Format::R32F:
                header.channels().insert((p + "Y").c_str(), Imf::Channel(Imf::FLOAT));
                break;
            case ExrLayer::Format::R32U:
                header.channels().insert((p + "Y").c_str(), Imf::Channel(Imf::UINT));
                break;
            }
        }

        Imf::OutputFile file(path.c_str(), header);

        Imf::FrameBuffer fb;
        for (const ExrLayer& l : layers)
        {
            const std::string p = prefix(l);
            char* base = const_cast<char*>(static_cast<const char*>(l.data));
            switch (l.format)
            {
            case ExrLayer::Format::RGBA16F:
            {
                const size_t px = 4 * sizeof(uint16_t);          // 8 bytes/pixel
                const size_t row = px * width;
                const char* names[4] = {"R", "G", "B", "A"};
                for (int c = 0; c < 4; ++c)
                    fb.insert((p + names[c]).c_str(),
                              Imf::Slice(Imf::HALF, base + c * sizeof(uint16_t), px, row));
                break;
            }
            case ExrLayer::Format::R32F:
                fb.insert((p + "Y").c_str(),
                          Imf::Slice(Imf::FLOAT, base, sizeof(float), sizeof(float) * width));
                break;
            case ExrLayer::Format::R32U:
                fb.insert((p + "Y").c_str(),
                          Imf::Slice(Imf::UINT, base, sizeof(uint32_t), sizeof(uint32_t) * width));
                break;
            }
        }

        file.setFrameBuffer(fb);
        file.writePixels(static_cast<int>(height));
    }
    catch (const std::exception&)
    {
        return false;
    }
    return true;
}

} // namespace bhr
