#pragma once

#include "Tools/PreviewParallel.h"
#include "Tools/Vegetation.h"
#include <algorithm>
#include <vector>

namespace bhr::preview {

// Separate row ownership for the camera and light buffers. Every band
// preserves front-to-back order, including ties in the depth test.
struct GroveRaster
{
    struct Rows { int begin, end; };
    struct Crown { glm::dvec3 p; double r; };
    struct Plant { const Vegetation::Tree* tree; double fade; int left, last; };
    template<class Item,int stride>
    struct Bands
    {
        std::vector<std::vector<Item>> bins;
        void Reset(int height)
        {
            bins.resize((height+stride-1)/stride);
            for (auto& bin : bins) bin.clear();
        }
        void Add(int first,int last,Item item)
        {
            if (first>last) return;
            for (int j=first/stride;j<=last/stride;++j) bins[j].push_back(item);
        }
        template<class Draw>
        void Render(int height,Draw draw) const
        {
            PreviewFor(int(bins.size()),[&](int i) {
                const Rows rows{i*stride,std::min(height,(i+1)*stride)};
                for (const auto& item : bins[i]) draw(item,rows);
            });
        }
    };
    Bands<Crown,64> shadows;
    Bands<Plant,16> trees;

    void Queue(const Vegetation::Tree& tree,double fade,double z,double x,double y,
               double focal,int w,int h)
    {
        const double radius=tree.heightKm*fade*1.08;
        int left=0,last=w-1,top=0,bottom=h-1;
        if (z>radius)
        {
            const double margin=focal*radius/(z-radius);
            const double dx=margin*(1+std::abs(x/z)),dy=margin*(1+std::abs(y/z));
            auto limit=[](double v,int size){ return int(std::clamp(v,-1.,double(size))); };
            left=std::max(0,limit(w*0.5+focal*(x/z)-dx,w));
            last=std::min(w-1,limit(w*0.5+focal*(x/z)+dx,w));
            top=std::max(0,limit(h*0.5-focal*(y/z)-dy,h));
            bottom=std::min(h-1,limit(h*0.5-focal*(y/z)+dy,h));
        }
        if (left<=last) trees.Add(top,bottom,{&tree,fade,left,last});
    }
};

} // namespace bhr::preview
