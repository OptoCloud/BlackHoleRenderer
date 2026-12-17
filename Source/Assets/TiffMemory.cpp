// Assets/TiffMemory.cpp - see TiffMemory.h.

#include "Assets/TiffMemory.h"

#include <fmt/format.h>

#include <algorithm>
#include <cstdarg>
#include <cstring>

namespace bhr::image::detail {

namespace {

TiffMemoryStream& Stream(thandle_t h) { return *static_cast<TiffMemoryStream*>(h); }

tmsize_t Read(thandle_t h, void* buf, tmsize_t size)
{
    TiffMemoryStream& s = Stream(h);
    if (size <= 0 || s.pos >= s.data.size())
        return 0;
    const uint64_t n = std::min<uint64_t>(static_cast<uint64_t>(size), s.data.size() - s.pos);
    std::memcpy(buf, s.data.data() + s.pos, static_cast<size_t>(n));
    s.pos += n;
    return static_cast<tmsize_t>(n);
}

tmsize_t Write(thandle_t h, void* buf, tmsize_t size)
{
    TiffMemoryStream& s = Stream(h);
    if (size <= 0)
        return 0;
    const uint64_t end = s.pos + static_cast<uint64_t>(size);
    if (end > s.data.size())
        s.data.resize(static_cast<size_t>(end));
    std::memcpy(s.data.data() + s.pos, buf, static_cast<size_t>(size));
    s.pos = end;
    return size;
}

toff_t Seek(thandle_t h, toff_t off, int whence)
{
    TiffMemoryStream& s = Stream(h);
    uint64_t base = 0;
    if (whence == SEEK_CUR)
        base = s.pos;
    else if (whence == SEEK_END)
        base = s.data.size();
    s.pos = base + off;
    return s.pos;
}

int Close(thandle_t) { return 0; }

toff_t Size(thandle_t h) { return Stream(h).data.size(); }

int Map(thandle_t, void**, toff_t*) { return 0; }

void Unmap(thandle_t, void*, toff_t) {}

// The message template only: formatting it would need the printf family.
int OnError(TIFF*, void* user, const char* module, const char* format, va_list)
{
    auto* s = static_cast<TiffMemoryStream*>(user);
    if (s->error.empty())
        s->error = fmt::format("{}: {}", module ? module : "libtiff", format ? format : "error");
    return 1;
}

int OnWarning(TIFF*, void*, const char*, const char*, va_list) { return 1; }

} // namespace

TIFF* OpenTiffMemory(TiffMemoryStream& stream, const char* mode)
{
    TIFFOpenOptions* opts = TIFFOpenOptionsAlloc();
    TIFFOpenOptionsSetErrorHandlerExtR(opts, OnError, &stream);
    TIFFOpenOptionsSetWarningHandlerExtR(opts, OnWarning, &stream);
    stream.pos = 0;
    TIFF* tif = TIFFClientOpenExt("memory", mode, &stream, Read, Write, Seek, Close, Size, Map, Unmap, opts);
    TIFFOpenOptionsFree(opts);
    return tif;
}

} // namespace bhr::image::detail
