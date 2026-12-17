#pragma once

#include <cmath>

namespace bhr::physics {

// Speed as a fraction of c. A Lorentz factor rounded just below unity is rest.
[[nodiscard]] inline double SpeedFromGamma(double gamma)
{
    return gamma > 1.0 ? std::sqrt(1.0 - 1.0 / (gamma * gamma)) : 0.0;
}

// 1 - beta = (1 - beta^2) / (1 + beta). This retains the small difference
// even when beta rounds to 1. Use the same observer for gamma and beta.
[[nodiscard]] inline double SpeedDeficit(double gamma, double beta)
{
    return 1.0 / (gamma * gamma * (1.0 + beta));
}

[[nodiscard]] inline double SpeedDeficitFromGamma(double gamma)
{
    return gamma > 1.0 ? SpeedDeficit(gamma, SpeedFromGamma(gamma)) : 1.0;
}

} // namespace bhr::physics
