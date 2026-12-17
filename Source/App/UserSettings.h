#pragma once

// App/UserSettings.h - the user's own settings file (user/settings.json): the generic part,
// with no Application or GUI dependency so the tests can drive it.
//
// A setting is one Row: where it lives in the file ("section"."key"), the variable, and its
// valid range. Saving and loading both walk the same table, so a setting cannot be written
// and forgotten on read; a new setting is one more row. Post-processing settings are not
// rows: they are the shared PostProcessSettings, stored under "post" by
// post::PostSettingsToJson / PostSettingsFromJson (one visitor line per field).
//
// Robustness rules (the file is hand-editable and outlives versions of the app):
//  - a missing key, a wrongly typed value or a non-finite number keeps the default;
//  - numbers are clamped to the row's range, integers are rounded;
//  - keys the table does not know are ignored (and dropped on the next save);
//  - a row may name the path an older version wrote it under (oldPath): read when the
//    current key is missing, never written;
//  - a file that is not a JSON object is ignored as a whole (defaults stay).

#include <nlohmann/json_fwd.hpp>

#include <string>
#include <variant>
#include <vector>

namespace bhr::settings {

struct Row
{
    const char* section;
    const char* key;
    std::variant<bool*, int*, float*, double*, std::string*> var;
    double lo = 0.0, hi = 0.0;          // valid range; lo == hi = none (bools and strings have none)
    const char* oldPath = nullptr;      // "section.key" (or "key" at the top level) an older file used
};

// Every row into j[section][key] (other content of j is kept).
void Write(nlohmann::json& j, const std::vector<Row>& rows);

// Every row whose value is present and valid in j; returns how many were applied.
int Read(const nlohmann::json& j, const std::vector<Row>& rows);

// The file as a JSON object, or a null json when it is missing or unreadable (warning set
// for a file that exists but is not a JSON object).
nlohmann::json LoadFile(const std::string& path, std::string* warning = nullptr);

// Writes through a temporary file and a rename, so a crash mid-write never leaves a
// truncated settings file behind. Creates the directory. False on failure.
bool SaveFile(const std::string& path, const nlohmann::json& j);

// Save-on-change with a debounce: Poll the current settings text now and then; it says
// "write now" once the text differs from what was last written and has stayed the same for
// `debounceSeconds` (so a dragged slider is written once, after it is let go).
class Autosave
{
public:
    explicit Autosave(double debounceSeconds = 1.0) : m_debounce(debounceSeconds) {}
    // The text that is on disk now (after loading or writing it).
    void MarkWritten(std::string text);
    // True when `text` should be written now; the caller writes it and calls MarkWritten.
    bool Poll(double now, const std::string& text);
    bool Pending() const { return m_havePending; }

private:
    double      m_debounce;
    std::string m_written;
    std::string m_pending;
    bool        m_havePending = false;
    double      m_changedAt   = 0.0;
};

// One settings file that is read once, then written: Save does nothing until Load has run, so
// an application that fails during start-up, before it read the file (shaders not found, no
// Vulkan device), cannot replace the user's file with its defaults. A missing or malformed
// file still counts as loaded: the defaults are then what the user has.
class File
{
public:
    explicit File(std::string path) : m_path(std::move(path)) {}
    const std::string& Path() const { return m_path; }
    bool Loaded() const { return m_loaded; }
    // LoadFile(Path()); marks the file loaded.
    nlohmann::json Load(std::string* warning = nullptr);
    // SaveFile(Path()) once loaded; false without touching the disk before that.
    bool Save(const nlohmann::json& j) const;

private:
    std::string m_path;
    bool        m_loaded = false;
};

} // namespace bhr::settings
