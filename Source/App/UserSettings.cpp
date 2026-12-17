#include "App/UserSettings.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <type_traits>

namespace bhr::settings {

using json = nlohmann::json;

namespace {

// j[section][key], or j[key] for an empty section; nullptr when absent.
const json* Find(const json& j, const std::string& section, const std::string& key)
{
    const json* s = &j;
    if (!section.empty())
    {
        const auto it = j.find(section);
        if (it == j.end() || !it->is_object()) return nullptr;
        s = &*it;
    }
    const auto k = s->find(key);
    return k == s->end() ? nullptr : &*k;
}

// "section.key" -> the value; a path without a dot is a top-level key.
const json* FindPath(const json& j, const char* path)
{
    const char* dot = std::strchr(path, '.');
    if (!dot) return Find(j, std::string(), path);
    return Find(j, std::string(path, dot), std::string(dot + 1));
}

// Applies v to the row's variable when it is valid; true when it was.
bool Apply(const json& v, const Row& r)
{
    return std::visit([&](auto* p) -> bool {
        using T = std::remove_pointer_t<decltype(p)>;
        if constexpr (std::is_same_v<T, bool>)
        {
            if (!v.is_boolean()) return false;
            *p = v.get<bool>();
            return true;
        }
        else if constexpr (std::is_same_v<T, std::string>)
        {
            if (!v.is_string()) return false;
            *p = v.get<std::string>();
            return true;
        }
        else
        {
            if (!v.is_number()) return false;
            double x = v.get<double>();
            if (!std::isfinite(x)) return false;
            if (r.hi > r.lo) x = std::clamp(x, r.lo, r.hi);
            if constexpr (std::is_integral_v<T>)
            {
                x = std::clamp(std::round(x), static_cast<double>(std::numeric_limits<T>::lowest()),
                               static_cast<double>(std::numeric_limits<T>::max()));
            }
            else if constexpr (std::is_same_v<T, float>)
            {
                if (std::abs(x) > static_cast<double>(std::numeric_limits<float>::max())) return false;
            }
            *p = static_cast<T>(x);
            return true;
        }
    }, r.var);
}

} // namespace

void Write(json& j, const std::vector<Row>& rows)
{
    if (!j.is_object()) j = json::object();
    for (const Row& r : rows)
        std::visit([&](auto* p) { j[r.section][r.key] = *p; }, r.var);
}

int Read(const json& j, const std::vector<Row>& rows)
{
    if (!j.is_object()) return 0;
    int applied = 0;
    for (const Row& r : rows)
    {
        const json* v = Find(j, r.section, r.key);
        if (!v && r.oldPath) v = FindPath(j, r.oldPath);
        if (v && Apply(*v, r)) ++applied;
    }
    return applied;
}

json LoadFile(const std::string& path, std::string* warning)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return json();
    json j = json::parse(f, nullptr, false);
    if (!j.is_object())
    {
        if (warning) *warning = path + " is not a JSON object: ignored, the defaults stay";
        return json();
    }
    return j;
}

bool SaveFile(const std::string& path, const json& j)
{
    std::error_code ec;
    const std::filesystem::path p(path);
    if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
    const std::filesystem::path tmp = p.string() + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f << j.dump(2) << "\n";
        f.flush();
        if (!f) return false;
    }
    std::filesystem::rename(tmp, p, ec);     // replaces an existing file
    if (ec)
    {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

json File::Load(std::string* warning)
{
    m_loaded = true;
    return LoadFile(m_path, warning);
}

bool File::Save(const json& j) const
{
    return m_loaded && SaveFile(m_path, j);
}

void Autosave::MarkWritten(std::string text)
{
    m_written = std::move(text);
    m_havePending = false;
}

bool Autosave::Poll(double now, const std::string& text)
{
    if (text == m_written)
    {
        m_havePending = false;              // changed and changed back: nothing to write
        return false;
    }
    if (!m_havePending || text != m_pending)
    {
        m_pending = text;
        m_havePending = true;
        m_changedAt = now;
        return false;
    }
    return now - m_changedAt >= m_debounce;
}

} // namespace bhr::settings
