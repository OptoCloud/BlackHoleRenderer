#pragma once
// Atmosphere/AtmoMath.h - double-precision helpers of the atmosphere reference: phase
// functions (all normalised to 1 over the sphere), Gauss-Legendre rules and the
// numeric constants. Distances are kilometres, coefficients 1/km, wavelengths nm.

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace bhr::atmo {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;

// 40 wavelengths, 380 to 770 nm in 10 nm steps (the centres of 10 nm bands).
constexpr int    kSpectralBins = 40;
constexpr double kLambdaMinNm  = 380.0;
constexpr double kLambdaStepNm = 10.0;
constexpr double LambdaNm(int i) { return kLambdaMinNm + kLambdaStepNm * i; }

// Unit peak, with z measured in standard deviations from the peak.
inline double GaussianPeak(double z) { return std::exp(-0.5 * z * z); }

// Rayleigh phase with depolarisation rho (Chandrasekhar's form as in Bucholtz 1995):
// 3 / (16 pi (1 + 2 g)) ((1 + 3 g) + (1 - g) mu^2), g = rho / (2 - rho). rho = 0 gives
// 3 / (16 pi) (1 + mu^2).
inline double PhaseRayleigh(double mu, double depol)
{
    const double g = depol / (2.0 - depol);
    return 3.0 / (16.0 * kPi * (1.0 + 2.0 * g)) * ((1.0 + 3.0 * g) + (1.0 - g) * mu * mu);
}

inline double PhaseHG(double mu, double g)
{
    const double d = 1.0 + g * g - 2.0 * g * mu;
    return (1.0 - g * g) / (4.0 * kPi * d * std::sqrt(d));
}

// Cornette-Shanks: Henyey-Greenstein times 3 (1 + mu^2) / (2 (2 + g^2)).
inline double PhaseCornetteShanks(double mu, double g)
{
    return PhaseHG(mu, g) * 3.0 * (1.0 + mu * mu) / (2.0 * (2.0 + g * g));
}

// Depolarisation from the King factor F = (6 + 3 rho) / (6 - 7 rho), and back.
inline double DepolFromKing(double king) { return 6.0 * (king - 1.0) / (3.0 + 7.0 * king); }
inline double KingFromDepol(double rho) { return (6.0 + 3.0 * rho) / (6.0 - 7.0 * rho); }

// n-point Gauss-Legendre rule on [-1, 1], n <= 64 (Newton on P_n at start-up).
struct GaussLegendre
{
    int n = 0;
    std::array<double, 64> x{};
    std::array<double, 64> w{};
    explicit GaussLegendre(int count);

    // Map nodes to a panel. Weights are still on [-1, 1] so callers can
    // scale either each contribution or the final sum by the half-width.
    template<class F>
    void ForEachNode(double mid, double half, F&& visit) const
    {
        for (int i = 0; i < n; ++i)
        {
            const auto j = static_cast<std::size_t>(i);
            visit(mid + half * x[j], w[j]);
        }
    }

    template<class F>
    double Integrate(double a, double b, F&& f) const
    {
        const double half = 0.5 * (b - a);
        double sum = 0.0;
        ForEachNode(0.5 * (a + b), half, [&](double t, double weight) { sum += weight * f(t); });
        return sum * half;
    }
};
const GaussLegendre& GaussLegendreRule(int n);   // cached for 1 <= n <= 64

// Small deterministic generator (PCG32) for the Monte Carlo paths.
class Pcg32
{
public:
    explicit Pcg32(uint64_t seed, uint64_t stream = 1)
    {
        m_inc = (stream << 1u) | 1u;
        Next();
        m_state += seed;
        Next();
    }
    uint32_t Next()
    {
        const uint64_t old = m_state;
        m_state = old * 6364136223846793005ULL + m_inc;
        const uint32_t xs = static_cast<uint32_t>(((old >> 18u) ^ old) >> 27u);
        const uint32_t rot = static_cast<uint32_t>(old >> 59u);
        return (xs >> rot) | (xs << ((~rot + 1u) & 31u));
    }
    // Uniform in [0, 1), 53 random bits.
    double Uniform()
    {
        const uint64_t a = Next() >> 5u, b = Next() >> 6u;
        return (static_cast<double>(a) * 67108864.0 + static_cast<double>(b)) * (1.0 / 9007199254740992.0);
    }

private:
    uint64_t m_state = 0;
    uint64_t m_inc = 1;
};

} // namespace bhr::atmo
