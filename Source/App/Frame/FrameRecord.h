#pragma once

// App/Frame/FrameRecord.h - the frame's trace and its GPU grade, by effective mode: the sky
// alone (far tier), the realtime preview, or the full render. Returns whether the picture
// changed (the output dither's seed advances only then).

#include <cstdint>

namespace bhr {

class  Renderer;
class  TileRenderer;
struct FrameView;
struct LiveView;
struct PostState;

struct RecordCtx
{
    Renderer&     renderer;
    LiveView&     live;
    TileRenderer& tile;
    PostState&    post;
};
[[nodiscard]] bool RecordView(const RecordCtx& c, const FrameView& view, uint64_t frameNo);

} // namespace bhr
