#include "Assets/RenderExr.h"

#include "BlackHole/Codes.hlsli"

#include <fmt/format.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <cstddef>
#include <iterator>

namespace bhr::exr {

namespace {

std::span<const std::byte> Bytes(const std::vector<float>& v) { return std::as_bytes(std::span(v)); }

Channel FloatChannel(std::string name, const std::vector<float>& v)
{
    return {std::move(name), PixelType::Float, Bytes(v).data(), sizeof(float), {}};
}

void Flatten(const nlohmann::json& j, const std::string& path, std::vector<Attribute>& out)
{
    if (j.is_object())
    {
        for (auto it = j.begin(); it != j.end(); ++it)
            Flatten(it.value(), path.empty() ? it.key() : path + "." + it.key(), out);
        return;
    }
    if (j.is_boolean()) { out.push_back({path, j.get<bool>() ? 1 : 0}); return; }
    if (j.is_number())
    {
        const double v = j.get<double>();
        if (std::isfinite(v)) out.push_back({path, v});
        return;
    }
    if (j.is_string())
    {
        if (!j.get_ref<const std::string&>().empty()) out.push_back({path, j.get<std::string>()});
        return;
    }
    if (j.is_array())
    {
        bool numbers = !j.empty();
        for (const auto& e : j) numbers = numbers && e.is_number();
        if (numbers && j.size() == 3)
        {
            out.push_back({path, Vec3d{j[0].get<double>(), j[1].get<double>(), j[2].get<double>()}});
            return;
        }
        for (std::size_t i = 0; i < j.size(); ++i) Flatten(j[i], fmt::format("{}.{}", path, i), out);
    }
}

} // namespace

Vec3d PixelDirection(const PinholeCamera& cam, int width, int height, int x, int y)
{
    // Shaders/Common/Camera.hlsl ReconstructWorldRayF: pixel row 0 is the top of the picture.
    const double t  = std::tan(0.5 * cam.fovY);
    const double ax = static_cast<double>(width) / static_cast<double>(height);
    const double nx = (2.0 * (x + 0.5) / width - 1.0) * t * ax;
    const double ny = (1.0 - 2.0 * (y + 0.5) / height) * t;
    Vec3d d{};
    for (int i = 0; i < 3; ++i) d[i] = cam.forward[i] + nx * cam.right[i] + ny * cam.up[i];
    const double n = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    for (double& v : d) v /= n;
    return d;
}

RenderExr::RenderExr(const TraceTargets& targets, const RenderExrOptions& options) : m_t(targets), m_o(options)
{
    const std::size_t n = static_cast<std::size_t>(m_t.width) * static_cast<std::size_t>(m_t.height);
    if (!m_o.dataLayers) return;
    m_closest.assign(n, 0.0f);
    m_escX.assign(n, 0.0f);
    m_escY.assign(n, 0.0f);
    m_escZ.assign(n, 0.0f);
    m_hitId.assign(n, 0.0f);
    m_hitMaxed.assign(n, 0.0f);
    m_samples.assign(n, 0.0f);
    m_steps.assign(n, 0.0f);
    for (std::size_t i = 0; i < n; ++i)
    {
        const std::uint32_t samples = m_t.ssaaCount[i];
        if (samples == 0u) continue;  // untraced: every layer 0
        const std::uint32_t mask = m_t.hitMask[i];
        const std::uint32_t id   = mask & HIT_KIND_MASK;
        m_hitId[i]    = static_cast<float>(id);
        m_hitMaxed[i] = (mask & HIT_FLAG_SUB_MAXED) != 0u ? 1.0f : 0.0f;
        m_samples[i]  = static_cast<float>(samples);
        m_steps[i]    = static_cast<float>(m_t.stepCount[i]);
        m_closest[i]  = m_t.closestR[i];
        if (id == HIT_ESCAPED)
        {
            m_escX[i] = m_t.escapeDir[i * 4 + 0];
            m_escY[i] = m_t.escapeDir[i * 4 + 1];
            m_escZ[i] = m_t.escapeDir[i * 4 + 2];
        }
    }
    if (!m_o.observerLayers) return;
    m_obsX.resize(n);
    m_obsY.resize(n);
    m_obsZ.resize(n);
    for (int y = 0; y < m_t.height; ++y)
        for (int x = 0; x < m_t.width; ++x)
        {
            const Vec3d d = PixelDirection(m_o.camera, m_t.width, m_t.height, x, y);
            const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(m_t.width) + static_cast<std::size_t>(x);
            m_obsX[i] = static_cast<float>(d[0]);
            m_obsY[i] = static_cast<float>(d[1]);
            m_obsZ[i] = static_cast<float>(d[2]);
        }
}

std::vector<Part> RenderExr::Parts(std::vector<Attribute> beautyAttributes) const
{
    std::vector<Part> parts;
    Part& beauty = parts.emplace_back();
    beauty.name = "beauty";
    beauty.compression = Compression::Piz;
    beauty.chromaticities = kRec709;
    const auto* c = std::as_bytes(m_t.color).data();
    beauty.channels = {{"R", PixelType::Half, c + 0, 8, {}},
                       {"G", PixelType::Half, c + 2, 8, {}},
                       {"B", PixelType::Half, c + 4, 8, {}}};
    beauty.attributes = BeautyColourAttributes();
    for (Attribute& a : beautyAttributes) beauty.attributes.push_back(std::move(a));
    if (!m_o.dataLayers) return parts;

    Part& data = parts.emplace_back();
    data.name = "data";
    data.compression = Compression::Zip;
    data.channels = {FloatChannel("closestR.Z", m_closest), FloatChannel("escapeDir.X", m_escX),
                     FloatChannel("escapeDir.Y", m_escY),   FloatChannel("escapeDir.Z", m_escZ),
                     FloatChannel("hit.id", m_hitId),       FloatChannel("hit.maxed", m_hitMaxed),
                     FloatChannel("samples.count", m_samples), FloatChannel("steps.count", m_steps)};
    if (m_o.observerLayers)
    {
        data.channels.push_back(FloatChannel("obsDir.X", m_obsX));
        data.channels.push_back(FloatChannel("obsDir.Y", m_obsY));
        data.channels.push_back(FloatChannel("obsDir.Z", m_obsZ));
    }
    data.attributes = DataPartLegend();
    return parts;
}

std::span<const float> RenderExr::Layer(std::string_view name) const
{
    if (name == "closestR.Z") return m_closest;
    if (name == "escapeDir.X") return m_escX;
    if (name == "escapeDir.Y") return m_escY;
    if (name == "escapeDir.Z") return m_escZ;
    if (name == "hit.id") return m_hitId;
    if (name == "hit.maxed") return m_hitMaxed;
    if (name == "samples.count") return m_samples;
    if (name == "steps.count") return m_steps;
    if (name == "obsDir.X") return m_obsX;
    if (name == "obsDir.Y") return m_obsY;
    if (name == "obsDir.Z") return m_obsZ;
    return {};
}

std::vector<Attribute> DataPartLegend()
{
    return {
        {"bhr:layers",
         std::string("closestR.Z: minimum Kerr radius of the centre ray, scene units (absorbed: outer horizon; "
                     "untraced: 0). escapeDir.X/Y/Z: unit exit direction, Kerr-Schild world axes, spin +Z "
                     "(0 0 0 unless escaped). hit.id: centre-ray class. hit.maxed: 1 if any ray of the pixel ran "
                     "out of steps. samples.count: rays traced (0 = untraced). steps.count: integrator steps of "
                     "the centre ray (0 = closed-form far field). obsDir.X/Y/Z (optional): arrival direction of "
                     "the pixel's light in the observer's rest frame, world-aligned axes.")},
        {"bhr:hitClasses",
         std::string("0 untraced, 1 absorbed, 2 escaped, 3 step budget exhausted, 4 disk / star / scene object")},
    };
}

std::vector<Attribute> BeautyColourAttributes()
{
    return {
        {"bhr:colorSpace", std::string("lin_rec709")},
        {"bhr:reference", std::string("scene")},
        {"bhr:beauty",
         std::string("scene-linear radiance before exposure, bloom and tone mapping; linear Rec.709 / sRGB "
                     "primaries, D65; the bhr:exposureEV and bhr:bloom values are NOT applied")},
    };
}

std::vector<Attribute> AttributesFromJson(const nlohmann::json& j, std::string_view prefix)
{
    std::vector<Attribute> flat;
    if (!j.is_object()) return flat;
    Flatten(j, {}, flat);
    for (Attribute& a : flat) a.name = std::string(prefix) + a.name;
    return flat;
}

std::vector<Attribute> MetadataAttributes(std::string_view jsonText)
{
    std::vector<Attribute> out;
    if (jsonText.empty()) return out;
    out.push_back({"comments", std::string(jsonText)});
    const nlohmann::json j = nlohmann::json::parse(jsonText, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return out;
    std::vector<Attribute> typed = AttributesFromJson(j);
    out.insert(out.end(), std::make_move_iterator(typed.begin()), std::make_move_iterator(typed.end()));
    return out;
}

} // namespace bhr::exr
