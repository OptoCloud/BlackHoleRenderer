#pragma once

#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <functional>
#include <queue>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace bhr::universe {

struct Runoff
{
    double flow = 0, sediment = 0, flour = 0;

    double Receive(const Runoff& source, double slope, double loose)
    {
        // Concentration approaches a local carrying capacity. Steep reaches
        // entrain loose bed material, slow reaches deposit their excess.
        const double capacity = slope / (0.06 + slope);
        flow += source.flow;
        const double exchange = 0.17*(source.sediment-source.flow*loose*capacity);
        sediment += source.sediment-exchange;
        flour += 0.987*source.flour;
        // Positive for deposition, negative for bed entrainment.
        return exchange+0.013*source.flour;
    }

    glm::dvec3 Colour(double salinity) const
    {
        using V = glm::dvec3;
        const V clear = glm::mix(V(0.021,0.105,0.077), V(0.005,0.035,0.068),salinity);
        if (flow <= 0) return clear;
        const double milk = std::clamp(flour/flow,0.,1.);
        const double mud = std::clamp(sediment/flow,0.,1.);
        const V glacial = glm::mix(clear,V(0.115,0.43,0.445),std::sqrt(milk));
        return glm::mix(glacial,V(0.35,0.185,0.061),1-std::exp(-3.4*mud));
    }
};

// Priority flood from the sea finds the lowest spill elevation of each
// depression. A cell drains to an earlier visit, including on flat saddles.
// Discharge is in relative units per survey interval, integrated over area.
struct Watershed
{
    struct Reach
    {
        int receiver = -1, basin = -1;
        double spill = 0;
        Runoff water;
        double demand = 0, evaporated = 0, bedChange = 0;
    };
    std::vector<Reach> reaches;
    std::vector<int> upstreamFirst;

    Watershed(std::span<const double> land,int width) : reaches(land.size())
    {
        if (width<=0 || land.empty() || land.size()%width) throw std::invalid_argument("Invalid drainage grid");
        const int height = int(land.size()/width);
        using Entry = std::pair<double,int>;
        std::priority_queue<Entry,std::vector<Entry>,std::greater<>> frontier;
        auto visit = [&](int i,int receiver,double spill) {
            reaches[i].receiver = receiver;
            reaches[i].spill = spill;
            frontier.emplace(spill,i);
        };
        for (int i=0;i<int(land.size());++i)
            if (land[i]<=0) visit(i,i,0);
        // A world without a sea has one terminal sink at its lowest point.
        if (frontier.empty())
        {
            const int sink = int(std::min_element(land.begin(),land.end())-land.begin());
            visit(sink,sink,land[sink]);
        }
        upstreamFirst.reserve(land.size());
        while (!frontier.empty())
        {
            const auto [level,i] = frontier.top();
            frontier.pop();
            upstreamFirst.push_back(i);
            for (int y=std::max(0,i/width-1);y<=std::min(height-1,i/width+1);++y)
                for (int dx=-1;dx<=1;++dx)
                {
                    const int j = y*width+(i%width+dx+width)%width;
                    if (reaches[j].receiver<0) visit(j,i,std::max(level,land[j]));
                }
        }
        // Unite touching flooded cells at one spill level. The first
        // visited member has the earliest outlet, so redirecting the
        // other members to it cannot form a cycle, even on a flat sill.
        std::vector<int> members;
        for (int root : upstreamFirst)
        {
            const double level = reaches[root].spill;
            if (land[root]<=0 || land[root]>=level || reaches[root].basin>=0) continue;
            members.assign(1,root);
            reaches[root].basin=root;
            for (size_t k=0;k<members.size();++k)
            {
                const int i = members[k];
                for (int y=std::max(0,i/width-1);y<=std::min(height-1,i/width+1);++y)
                    for (int dx=-1;dx<=1;++dx)
                    {
                        const int j = y*width+(i%width+dx+width)%width;
                        auto& cell = reaches[j];
                        if (cell.basin>=0 || land[j]>=level || cell.spill!=level) continue;
                        cell.basin=root;
                        cell.receiver=root;
                        members.push_back(j);
                    }
            }
        }
        std::reverse(upstreamFirst.begin(),upstreamFirst.end());
    }

    // Lakes retain sediment as flow slows. Evaporation can consume the
    // entire inflow. Only the remaining discharge reaches the next cell.
    void Transfer(int i,double demand,double loose,double distanceKm)
    {
        auto& from = reaches[i];
        if (from.receiver==i) return;
        auto& to = reaches[from.receiver];
        Runoff out = from.water;
        if (from.basin>=0 && from.basin!=i)
        {
            to.demand += demand;
            to.water.flow += out.flow;
            to.water.sediment += out.sediment;
            to.water.flour += out.flour;
            return;
        }
        if (from.basin==i)
        {
            from.demand += demand;
            from.evaporated = std::min(from.demand,out.flow);
            const double through = out.flow>0 ? (out.flow-from.evaporated)/out.flow : 0;
            from.bedChange += (1-0.2*through)*out.sediment+(1-0.65*through)*out.flour;
            out.sediment *= 0.2*through;
            out.flour *= 0.65*through;
            out.flow -= from.evaporated;
        }
        const double slope = (from.spill-to.spill)/distanceKm;
        from.bedChange += to.water.Receive(out,slope,loose);
    }
};

} // namespace bhr::universe
