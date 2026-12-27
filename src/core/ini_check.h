#pragma once
#include "ini_file.h"
#include "setting_db.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace fo4 {

// Which of the game's settings a file feeds. Fallout 4 loads them in this order; later files win.
//   normal settings:  Fallout4.ini, Fallout4Custom.ini, then Data\<plugin>.ini for each active plugin
//   Prefs settings:   Fallout4.ini, Fallout4Prefs.ini
enum class IniRole { Main, Custom, Prefs, Plugin };

struct IniSource {
    IniFile file;
    IniRole role = IniRole::Main;
};

enum class Verdict {
    Works,      // the game reads this line and uses it
    NoEffect,   // the line does nothing
    Problem,    // the line does something other than what it says
    Unknown,    // not in the list, so nothing can be said
};

struct Finding {
    size_t source = 0;               // index of the IniSource
    int line = 0;
    std::string section, key, value;
    Verdict verdict = Verdict::Unknown;
    std::string headline;            // a few words
    std::string detail;              // one or two plain sentences
    const SettingInfo* setting = nullptr;
    bool removable = false;          // switching the line off changes nothing in the game
    std::string live;                // value in the running game; empty when not known
};

// The INI files of active mods, in the order the game loads them: one for each line of Plugins.txt that starts with *.
std::vector<std::string> ActivePluginInis(std::string_view pluginsTxt);

struct Report {
    std::vector<Finding> findings;
    std::vector<std::pair<size_t, IniProblem>> problems;   // source index, problem
    int Count(Verdict verdict) const;
};

using LiveValue = std::function<std::optional<std::string>(const SettingInfo&)>;

Report CheckInis(const std::vector<IniSource>& sources, const SettingDatabase& settings, const LiveValue& live = {});
// The file with every removable line turned into a comment that says why. Nothing else is touched.
std::string CleanedIni(const Report& report, const std::vector<IniSource>& sources, size_t source, int* removed = nullptr);
std::string FormatReport(const Report& report, const std::vector<IniSource>& sources);

// How the game turns the text of an INI value into the stored value, by the first letter of the setting's name.
// Returns the stored value as text. Sets warning when the result isn't what the text suggests.
std::string StoredValue(std::string_view name, std::string_view text, std::string& warning);
bool SameValue(std::string_view name, std::string_view a, std::string_view b);

const char* VerdictName(Verdict verdict);

}  // namespace fo4
