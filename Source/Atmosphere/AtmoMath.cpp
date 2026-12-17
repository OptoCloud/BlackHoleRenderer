#include "Atmosphere/AtmoMath.h"

#include <map>
#include <mutex>
#include <stdexcept>

namespace bhr::atmo {

GaussLegendre::GaussLegendre(int count)
    : n(count)
{
    if (n < 1 || n > static_cast<int>(x.size()))
        throw std::invalid_argument("Gauss-Legendre order must be between 1 and 64");
    for (int i = 0; i < n; ++i)
    {
        double z = std::cos(kPi * (i + 0.75) / (n + 0.5));
        double dp = 1.0;
        for (int it = 0; it < 100; ++it)
        {
            double p1 = 1.0, p2 = 0.0;
            for (int j = 1; j <= n; ++j)
            {
                const double p3 = p2;
                p2 = p1;
                p1 = ((2.0 * j - 1.0) * z * p2 - (j - 1.0) * p3) / j;
            }
            dp = n * (z * p1 - p2) / (z * z - 1.0);
            const double dz = p1 / dp;
            z -= dz;
            if (std::abs(dz) < 1e-16) break;
        }
        x[static_cast<size_t>(i)] = z;
        w[static_cast<size_t>(i)] = 2.0 / ((1.0 - z * z) * dp * dp);
    }
}

const GaussLegendre& GaussLegendreRule(int n)
{
    static std::mutex mutex;
    static std::map<int, GaussLegendre> cache;
    const std::lock_guard<std::mutex> lock(mutex);
    auto it = cache.find(n);
    if (it == cache.end()) it = cache.emplace(n, GaussLegendre(n)).first;
    return it->second;
}

} // namespace bhr::atmo
