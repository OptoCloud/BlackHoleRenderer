#include "Universe/ObjectId.h"

namespace bhr::universe {

const char* KindName(Kind k)
{
    switch (k)
    {
    case Kind::Star:        return "Star";
    case Kind::Planet:      return "Planet";
    case Kind::Moon:        return "Moon";
    case Kind::GalaxyPoint: return "GalaxyPoint";
    case Kind::BlackHole:   return "BlackHole";
    case Kind::Count:       break;
    }
    return "?";
}

} // namespace bhr::universe
