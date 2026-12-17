#include "Assets/ExrReader.h"

#include <ImfChannelList.h>
#include <ImfFrameBuffer.h>
#include <ImfInputFile.h>

#include <cstddef>
#include <cstdint>
#include <algorithm>
#include <exception>

namespace bhr {

bool ReadExrChannels(const std::string& path, golden::Image& out, std::string* error)
{
    try
    {
        Imf::InputFile file(path.c_str());
        const Imath::Box2i dw = file.header().dataWindow();
        const int w = dw.max.x - dw.min.x + 1;
        const int h = dw.max.y - dw.min.y + 1;
        const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);

        out = {};
        out.width = w;
        out.height = h;

        // Raw storage per channel, read in its own type, converted afterwards.
        struct Raw
        {
            std::string name;
            Imf::PixelType type;
            std::vector<Imath::half> half;
            std::vector<float> flt;
            std::vector<std::uint32_t> uint;
        };
        std::vector<Raw> raws;
        Imf::FrameBuffer fb;
        for (auto it = file.header().channels().begin(); it != file.header().channels().end(); ++it)
        {
            Raw& r = raws.emplace_back();
            r.name = it.name();
            r.type = it.channel().type;
        }
        std::size_t i = 0;
        for (auto it = file.header().channels().begin(); it != file.header().channels().end(); ++it, ++i)
        {
            Raw& r = raws[i];
            char* base = nullptr;
            std::size_t stride = 0;
            switch (r.type)
            {
            case Imf::HALF:  r.half.resize(n); base = reinterpret_cast<char*>(r.half.data()); stride = 2; break;
            case Imf::FLOAT: r.flt.resize(n);  base = reinterpret_cast<char*>(r.flt.data());  stride = 4; break;
            default:         r.uint.resize(n); base = reinterpret_cast<char*>(r.uint.data()); stride = 4; break;
            }
            fb.insert(r.name.c_str(),
                      Imf::Slice(r.type, base - (static_cast<std::ptrdiff_t>(dw.min.x) + static_cast<std::ptrdiff_t>(dw.min.y) * w) * static_cast<std::ptrdiff_t>(stride),
                                 stride, stride * static_cast<std::size_t>(w)));
        }
        file.setFrameBuffer(fb);
        file.readPixels(dw.min.y, dw.max.y);

        for (Raw& r : raws)
        {
            golden::Channel c;
            c.name = r.name;
            c.kind = golden::KindForChannel(r.name, r.type == Imf::UINT);
            c.data.resize(n);
            for (std::size_t k = 0; k < n; ++k)
            {
                switch (r.type)
                {
                case Imf::HALF:  c.data[k] = static_cast<float>(r.half[k]); break;
                case Imf::FLOAT: c.data[k] = r.flt[k]; break;
                default:         c.data[k] = static_cast<float>(r.uint[k]); break;
                }
            }
            out.channels.push_back(std::move(c));
        }
        // The channel list iterates in name order already; keep it explicit.
        std::sort(out.channels.begin(), out.channels.end(),
                  [](const golden::Channel& a, const golden::Channel& b) { return a.name < b.name; });
        return true;
    }
    catch (const std::exception& e)
    {
        if (error)
            *error = path + ": " + e.what();
        return false;
    }
}

} // namespace bhr
