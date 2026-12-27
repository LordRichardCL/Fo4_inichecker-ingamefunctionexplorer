#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace fo4 {

// One "key=value" line of an INI file, with what Windows makes of it.
struct IniEntry {
    int line = 0;
    std::string section;
    std::string key;
    std::string value;           // trimmed, one pair of quotes removed, as GetPrivateProfileString returns it
    bool shadowed = false;       // Windows never returns this line
    bool repeatedSection = false; // shadowed because its [section] appeared earlier in the file
    bool hiddenByFormat = false; // shadowed because Windows can't see the section, see ParseIni
    int shadowedBy = 0;          // line that wins instead, 0 if there is none
};

struct IniProblem {
    int line = 0;
    std::string text;
};

struct IniFile {
    std::string name;            // shown to the user
    std::vector<IniEntry> entries;
    std::vector<IniProblem> problems;
    bool readable = false;
    std::string text;            // the file as it is, for making a cleaned copy
};

IniFile ParseIni(std::string name, std::string_view text);
IniFile LoadIni(std::string name, const std::string& path);

bool ReadFile(const std::string& path, std::string& text);

// Takes the Windows user name out of every "C:\Users\name\..." path, for files that get passed around.
std::string HideUserNames(std::string_view text);

std::string Lower(std::string_view text);
std::string_view Trim(std::string_view text);
bool EqualNoCase(std::string_view a, std::string_view b);

}  // namespace fo4
