#include "Atmosphere/Derive.h"

#include "Atmosphere/AtmoMath.h"
#include "Atmosphere/SpectralData.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace bhr::atmo {

double SaturationVapourPressure(double kelvin)
{
    if (kelvin < 150.0) return 0.0;
    const double c = kelvin - 273.15;
    return 611.2 * std::exp(17.62 * c / (243.12 + c));
}

double InterpBlueGreenRed(const std::array<double, 3>& v, double l)
{
    if (l <= 440.0) return v[0];
    if (l >= 680.0) return v[2];
    if (l <= 550.0) return v[0] + (v[1] - v[0]) * (l - 440.0) / 110.0;
    return v[1] + (v[2] - v[1]) * (l - 550.0) / 130.0;
}

double InterpRgb(const std::array<double, 3>& rgb, double l)
{
    return InterpBlueGreenRed({rgb[2], rgb[1], rgb[0]}, l);
}

double Hydrostatic::At(const std::vector<double>& table, double h) const
{
    const double t = std::clamp(h / dhKm, 0.0, static_cast<double>(table.size() - 1));
    const size_t i = std::min(static_cast<size_t>(t), table.size() - 2);
    const double f = t - static_cast<double>(i);
    return table[i] * (1.0 - f) + table[i + 1] * f;
}

double TemperatureAt(const AtmosphereDesc& d, double h)
{
    double T = d.surfaceTempK;
    const int n = std::max(1, std::min(d.temperatureLayers, static_cast<int>(d.temperature.size())));
    for (int i = 0; i < n; ++i)
    {
        const double base = d.temperature[static_cast<size_t>(i)].baseKm;
        const double top = (i + 1 < n) ? d.temperature[static_cast<size_t>(i + 1)].baseKm : 1e30;
        const double lapse = d.temperature[static_cast<size_t>(i)].lapseKPerKm;
        if (h <= top) return std::max(T + lapse * (h - base), 1.0);
        T += lapse * (top - base);
    }
    return std::max(T, 1.0);
}

Hydrostatic BuildHydrostatic(const AtmosphereDesc& d, double meanMolarMass, double topKm, int cells)
{
    Hydrostatic hs;
    hs.dhKm = topKm / cells;
    hs.temperatureK.resize(static_cast<size_t>(cells) + 1);
    hs.pressurePa.resize(static_cast<size_t>(cells) + 1);
    const double m = meanMolarMass / kAvogadro;   // kg per molecule
    auto f = [&](double h)   // -d ln P / dh in 1/km
    {
        const double g = d.surfaceGravity * std::pow(d.radiusKm / (d.radiusKm + h), 2.0);
        return m * g / (kBoltzmann * TemperatureAt(d, h)) * 1000.0;
    };
    std::vector<double> bases;
    for (int i = 1; i < std::min(d.temperatureLayers, static_cast<int>(d.temperature.size())); ++i)
        bases.push_back(d.temperature[static_cast<size_t>(i)].baseKm);
    const GaussLegendre& gl = GaussLegendreRule(8);
    double lnP = std::log(d.surfacePressurePa);
    for (int i = 0; i <= cells; ++i)
    {
        const double h = i * hs.dhKm;
        hs.temperatureK[static_cast<size_t>(i)] = TemperatureAt(d, h);
        hs.pressurePa[static_cast<size_t>(i)] = std::exp(lnP);
        if (i == cells) break;
        std::vector<double> cuts{h, h + hs.dhKm};
        for (double b : bases)
            if (b > h && b < h + hs.dhKm) cuts.push_back(b);
        std::sort(cuts.begin(), cuts.end());
        for (size_t c = 0; c + 1 < cuts.size(); ++c)
        {
            const double mid = 0.5 * (cuts[c] + cuts[c + 1]), half = 0.5 * (cuts[c + 1] - cuts[c]);
            double s = 0.0;
            for (int j = 0; j < gl.n; ++j) s += gl.w[static_cast<size_t>(j)] * f(mid + half * gl.x[static_cast<size_t>(j)]);
            lnP -= s * half;
        }
    }
    return hs;
}

namespace {

constexpr int kTableCells = 512;

struct Mix { std::array<double, kGasCount> x{}; };

Mix NormalisedMix(const AtmosphereDesc& d, double vapour)
{
    Mix mx;
    const GasMix& g = d.gas;
    const double sum = g.n2 + g.o2 + g.co2 + g.ar + g.h2 + g.he + g.ch4;
    const double s = sum > 0.0 ? (1.0 - vapour) / sum : 0.0;
    mx.x[static_cast<size_t>(Gas::N2)] = g.n2 * s;
    mx.x[static_cast<size_t>(Gas::O2)] = g.o2 * s;
    mx.x[static_cast<size_t>(Gas::Ar)] = g.ar * s;
    mx.x[static_cast<size_t>(Gas::CO2)] = g.co2 * s;
    mx.x[static_cast<size_t>(Gas::H2)] = g.h2 * s;
    mx.x[static_cast<size_t>(Gas::He)] = g.he * s;
    mx.x[static_cast<size_t>(Gas::CH4)] = g.ch4 * s;
    mx.x[static_cast<size_t>(Gas::H2O)] = sum > 0.0 ? vapour : 0.0;
    return mx;
}

Component MakeAerosol(const AerosolLayer& a, const AtmoMedium& m, double rh, const char* name)
{
    const AerosolKindData& kd = AerosolKindInfo(a.kind);
    const bool custom = a.kind == AerosolKind::Custom || a.overrideOptics;
    const double alpha = a.angstrom >= 0.0 ? a.angstrom : kd.angstrom;
    const double scale = a.scaleHeightKm > 0.0 ? a.scaleHeightKm : kd.scaleHeightKm;
    Component c;
    c.name = name;
    if (a.topKm > a.baseKm) c.profile = {ProfileKind::Layer, 0.0, a.baseKm, a.topKm};
    else c.profile = {ProfileKind::Exponential, scale, 0.0, 0.0};
    const double column = ProfileColumn(m, c.profile);
    const double growth = std::pow(1.0 - std::min(rh, 0.99), -kd.hygroscopicGamma);
    const size_t nb = m.Bins();
    c.sigmaS.resize(nb);
    c.sigmaA.resize(nb);
    c.g.resize(nb);
    c.phase = PhaseKind::CornetteShanks;
    for (size_t b = 0; b < nb; ++b)
    {
        const double l = m.wavelengthNm[b];
        const double ext = a.aod550 * std::pow(l / 550.0, -alpha) / std::max(column, 1e-30);
        const double ssa = std::clamp(InterpBlueGreenRed(custom ? a.ssa : kd.ssa, l), 0.0, 1.0);
        // Water uptake swells the scattering; the dry core's absorption stays.
        c.sigmaS[b] = ext * ssa * growth;
        c.sigmaA[b] = ext * (1.0 - ssa);
        const double g0 = InterpBlueGreenRed(custom ? a.g : kd.g, l);
        c.g[b] = std::min(0.95, g0 + 0.08 * (1.0 - 1.0 / growth));   // swollen particles are more forward
    }
    return c;
}

Component MakeAbsorber(const AtmoMedium& m, const AbsorberLayer& a, double (*xs)(double), const char* name)
{
    Component c;
    c.name = name;
    c.profile = a.peakKm > 0.0 ? Profile{ProfileKind::Gaussian, a.widthKm, a.peakKm, 0.0}
                               : Profile{ProfileKind::Exponential, std::max(a.widthKm, 0.1), 0.0, 0.0};
    const double column = ProfileColumn(m, c.profile);
    const size_t nb = m.Bins();
    c.sigmaS.assign(nb, 0.0);
    c.sigmaA.resize(nb);
    for (size_t b = 0; b < nb; ++b) c.sigmaA[b] = xs(m.wavelengthNm[b]) * a.columnDU * kDobson / column;
    return c;
}

} // namespace

AtmoMedium DeriveAtmosphere(const AtmosphereDesc& d, DerivedInfo* info)
{
    DerivedInfo inf;
    // Water vapour at the surface from the relative humidity.
    const double es = SaturationVapourPressure(d.surfaceTempK);
    const double vapour = d.surfacePressurePa > 0.0 ? std::clamp(d.relativeHumidity * es / d.surfacePressurePa, 0.0, 0.1) : 0.0;
    const Mix mix = NormalisedMix(d, vapour);
    double molarMass = 0.0;
    for (int i = 0; i < kGasCount; ++i) molarMass += mix.x[static_cast<size_t>(i)] * GasMolarMass(static_cast<Gas>(i));
    inf.meanMolarMass = molarMass;
    inf.vapourFraction = mix.x[static_cast<size_t>(Gas::H2O)];

    AtmoMedium m;
    m.radiusKm = d.radiusKm;
    const double kT = kBoltzmann * d.surfaceTempK;
    const double massKg = molarMass / kAvogadro;
    inf.surfaceScaleHeightKm = molarMass > 0.0 ? kT / (massKg * d.surfaceGravity) / 1000.0 : 8.0;
    m.topKm = d.topKm > 0.0 ? d.topKm : 12.0 * inf.surfaceScaleHeightKm;
    inf.topKm = m.topKm;
    m.wavelengthNm.resize(kSpectralBins);
    for (int i = 0; i < kSpectralBins; ++i) m.wavelengthNm[static_cast<size_t>(i)] = LambdaNm(i);
    const size_t nb = m.Bins();
    m.groundAlbedo.resize(nb);
    for (size_t b = 0; b < nb; ++b) m.groundAlbedo[b] = InterpRgb(d.groundAlbedoRgb, m.wavelengthNm[b]);

    // Gas density: N(h) / N(0) = P T0 / (P0 T).
    if (molarMass > 0.0)
    {
        const Hydrostatic hs = BuildHydrostatic(d, molarMass, m.topKm, kTableCells);
        m.gasDhKm = hs.dhKm;
        m.gasLnRatio.resize(hs.pressurePa.size());
        for (size_t i = 0; i < hs.pressurePa.size(); ++i)
            m.gasLnRatio[i] = std::log(hs.pressurePa[i] * d.surfaceTempK / (d.surfacePressurePa * hs.temperatureK[i]));

        // Rayleigh from the mix.
        const double N0 = d.surfacePressurePa / kT;   // molecules / m^3
        Component r;
        r.name = "rayleigh";
        r.profile = {ProfileKind::Gas, 0.0, 0.0, 0.0};
        r.sigmaS.resize(nb);
        r.sigmaA.assign(nb, 0.0);
        r.phase = PhaseKind::Rayleigh;
        for (size_t b = 0; b < nb; ++b)
        {
            const double l = m.wavelengthNm[b];
            double sigma = 0.0, sigmaNoKing = 0.0;
            for (int i = 0; i < kGasCount; ++i)
            {
                const double x = mix.x[static_cast<size_t>(i)];
                if (x <= 0.0) continue;
                const Gas g = static_cast<Gas>(i);
                const double s = RayleighCrossSection(g, l);
                sigma += x * s;
                sigmaNoKing += x * s / GasKing(g, l);
            }
            r.sigmaS[b] = N0 * sigma * 1000.0;   // 1/m -> 1/km
            if (std::abs(l - 550.0) < 1.0)
            {
                const double king = sigmaNoKing > 0.0 ? sigma / sigmaNoKing : 1.0;
                r.depol = DepolFromKing(king);
            }
        }
        inf.depolarisation550 = r.depol;
        inf.surfaceRayleigh550 = r.sigmaS[17];
        m.components.push_back(std::move(r));
        inf.rayleighDepth550 = VerticalDepth(m, m.components.back())[17];
    }

    // Absorbers.
    if (d.ozone.columnDU > 0.0) m.components.push_back(MakeAbsorber(m, d.ozone, &OzoneCrossSection, "ozone"));
    if (d.no2.columnDU > 0.0) m.components.push_back(MakeAbsorber(m, d.no2, &No2CrossSection, "no2"));
    if (d.extraDepthRgb[0] + d.extraDepthRgb[1] + d.extraDepthRgb[2] > 0.0)
    {
        Component c;
        c.name = "extra";
        c.profile = {ProfileKind::Exponential, d.extraScaleHeightKm, 0.0, 0.0};
        const double column = ProfileColumn(m, c.profile);
        c.sigmaS.assign(nb, 0.0);
        c.sigmaA.resize(nb);
        for (size_t b = 0; b < nb; ++b) c.sigmaA[b] = InterpRgb(d.extraDepthRgb, m.wavelengthNm[b]) / column;
        m.components.push_back(std::move(c));
    }
    // Aerosols.
    static constexpr std::array<const char*, 2> names = {"aerosol0", "aerosol1"};
    for (size_t i = 0; i < d.aerosol.size(); ++i)
        if (d.aerosol[i].kind != AerosolKind::None && d.aerosol[i].aod550 > 0.0)
            m.components.push_back(MakeAerosol(d.aerosol[i], m, d.relativeHumidity, names[i]));

    const double ext550 = m.ExtinctionBin(0.0, 17);
    inf.visibilityKm = ext550 > 0.0 ? 3.912 / ext550 : 1e9;
    if (info) *info = inf;
    return m;
}

} // namespace bhr::atmo
