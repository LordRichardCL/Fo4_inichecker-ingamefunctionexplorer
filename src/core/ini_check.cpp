#include "ini_check.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>

namespace fo4 {

const char* VerdictName(Verdict verdict)
{
    switch (verdict) {
    case Verdict::Works: return "Works";
    case Verdict::NoEffect: return "No effect";
    case Verdict::Problem: return "Problem";
    default: return "Unknown";
    }
}

int Report::Count(Verdict verdict) const
{
    int n = 0;
    for (const Finding& f : findings)
        n += f.verdict == verdict;
    return n;
}

// GetPrivateProfileInt: optional sign, then digits; stops at the first other character; no digits gives 0.
static long long ProfileInt(std::string_view text, bool& clean)
{
    text = Trim(text);
    size_t i = 0;
    const bool negative = i < text.size() && text[i] == '-';
    if (i < text.size() && (text[i] == '-' || text[i] == '+'))
        ++i;
    const size_t start = i;
    unsigned long long value = 0;
    int base = 10;
    if (text.size() > i + 2 && text[i] == '0' && (text[i + 1] == 'x' || text[i + 1] == 'X')) {
        base = 16;
        i += 2;
    }
    for (; i < text.size(); ++i) {
        const char c = text[i];
        int digit = c >= '0' && c <= '9' ? c - '0' : -1;
        if (base == 16 && digit < 0)
            digit = c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (digit < 0)
            break;
        value = value * base + digit;
    }
    clean = i == text.size() && i > start;
    const uint32_t wrapped = static_cast<uint32_t>(value);
    return negative ? -static_cast<long long>(static_cast<int32_t>(wrapped)) : static_cast<long long>(wrapped);
}

std::string StoredValue(std::string_view name, std::string_view text, std::string& warning)
{
    warning.clear();
    // A trailing "; comment" is part of the value for Windows, but harmless after a number.
    std::string_view shown = Trim(text.substr(0, text.find(';')));
    bool clean = false;
    char buffer[64];
    switch (name.empty() ? 's' : name.front()) {
    case 'b': {
        const long long value = ProfileInt(text, clean);
        if (EqualNoCase(shown, "true") || EqualNoCase(shown, "yes") || EqualNoCase(shown, "on"))
            warning = "The game only understands numbers here, so \"" + std::string(shown) + "\" is read as 0 (off). Use 1.";
        else if (value == 0 && !shown.empty() && !EqualNoCase(shown, "0") && !EqualNoCase(shown, "false") &&
                 !EqualNoCase(shown, "no") && !EqualNoCase(shown, "off") && ProfileInt(shown, clean) == 0 && !clean)
            warning = "The game can't read \"" + std::string(shown) + "\" as a number, so this is off.";
        else if (shown.empty())
            warning = "There is no value, so this is read as 0 (off).";
        return value ? "1" : "0";
    }
    case 'i':
    case 'c':
    case 'h':
    case 'u': {
        const long long value = ProfileInt(text, clean);
        ProfileInt(shown, clean);
        if (shown.empty())
            warning = "There is no value, so this is read as 0.";
        else if (!clean)
            warning = "This setting takes a whole number. The game reads \"" + std::string(shown) + "\" as " +
                      std::to_string(value) + ".";
        const uint32_t bits = static_cast<uint32_t>(value);
        if (name.front() == 'i')
            return std::to_string(static_cast<int32_t>(bits));
        if (name.front() == 'c')
            return std::to_string(static_cast<int>(static_cast<signed char>(bits)));
        return std::to_string(name.front() == 'h' ? bits & 0xFF : bits);
    }
    case 'f': {
        const std::string copy(Trim(text));
        float value = 0;
        if (std::sscanf(copy.c_str(), "%f", &value) != 1) {
            warning = "The game can't read this as a number, so the line is ignored and the earlier value stays.";
            return {};
        }
        if (shown.find(',') != std::string_view::npos)
            warning = "Decimals need a point, not a comma. The game stops reading at the comma.";
        std::snprintf(buffer, sizeof buffer, "%g", value);
        return buffer;
    }
    default:
        return std::string(text);
    }
}

bool SameValue(std::string_view name, std::string_view a, std::string_view b)
{
    std::string ignored;
    const std::string x = StoredValue(name, a, ignored), y = StoredValue(name, b, ignored);
    if (!name.empty() && name.front() == 'f' && !x.empty() && !y.empty()) {
        const double p = std::atof(x.c_str()), q = std::atof(y.c_str());
        return std::fabs(p - q) <= 1e-4 * std::fmax(1.0, std::fmax(std::fabs(p), std::fabs(q)));
    }
    return EqualNoCase(x, y);
}

std::vector<std::string> ActivePluginInis(std::string_view text)
{
    std::vector<std::string> names;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view row = Trim(text.substr(0, end));
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (!row.starts_with('*'))
            continue;
        row.remove_prefix(1);
        const std::string lower = Lower(row);
        size_t cut = std::string::npos;
        for (const char* type : { ".esp", ".esl", ".esm" })
            if (cut == std::string::npos)
                cut = lower.find(type);
        if (cut == std::string::npos)
            continue;
        std::string name = std::string(row.substr(0, cut)) + ".ini";
        bool known = false;
        for (const std::string& n : names)
            known = known || EqualNoCase(n, name);
        if (!known)
            names.push_back(std::move(name));
    }
    return names;
}

static bool Feeds(IniRole role, bool prefs)
{
    return role == IniRole::Main || (prefs ? role == IniRole::Prefs : role != IniRole::Prefs);
}

static std::string Where(const std::vector<IniSource>& sources, size_t source, int line)
{
    return sources[source].file.name + " line " + std::to_string(line);
}

Report CheckInis(const std::vector<IniSource>& sources, const SettingDatabase& settings, const LiveValue& live)
{
    Report report;
    std::unordered_map<const SettingInfo*, size_t> winner;   // setting -> finding that decides its value

    for (size_t s = 0; s < sources.size(); ++s) {
        const IniSource& source = sources[s];
        for (const IniProblem& p : source.file.problems)
            report.problems.emplace_back(s, p);

        for (const IniEntry& e : source.file.entries) {
            Finding f;
            f.source = s;
            f.line = e.line;
            f.section = e.section;
            f.key = e.key;
            f.value = e.value;
            const SettingInfo* setting = settings.Find(e.key, e.section);
            f.setting = setting;

            const auto say = [&f](Verdict verdict, std::string headline, std::string detail) {
                f.verdict = verdict;
                f.headline = std::move(headline);
                f.detail = std::move(detail);
            };
            std::string warning;
            const std::string stored = StoredValue(e.key, e.value, warning);

            if (!setting) {
                std::string sections;
                for (const SettingInfo* other : settings.FindName(e.key))
                    sections += (sections.empty() ? "[" : ", [") + std::string(other->Section()) + "]";
                if (!sections.empty())
                    say(Verdict::NoEffect, "Wrong section", "This setting belongs under " + sections + ", not [" + e.section + "]. The game doesn't see it here.");
                else if (settings.Complete())
                    say(Verdict::NoEffect, "Not a Fallout 4 setting", "The running game has no setting with this name. It may come from another game, or be used by a mod.");
                else
                    say(Verdict::Unknown, "Not in my list", "I can't say whether the game uses this. The in-game checker can, because it asks the game itself.");
            } else if (e.shadowed) {
                if (e.hiddenByFormat)
                    say(Verdict::NoEffect, "Hidden from Windows", "This file is saved as \"UTF-8 with BOM\", which hides its first section. Save it as plain UTF-8 or ANSI.");
                else if (e.repeatedSection)
                    say(Verdict::NoEffect, "Repeated section", "[" + e.section + "] appears earlier in this file, and Windows only reads the first one. Move this line up there.");
                else
                    say(Verdict::NoEffect, "Duplicate line", "Line " + std::to_string(e.shadowedBy) + " already sets this, and only the first one counts.");
            } else if (!Feeds(source.role, setting->prefs)) {
                if (setting->prefs)
                    say(Verdict::NoEffect, "Wrong file", "The game only reads this setting from Fallout4.ini and Fallout4Prefs.ini, so it does nothing here.");
                else
                    say(Verdict::NoEffect, "Wrong file", "The game doesn't read this setting from Fallout4Prefs.ini. Put it in Fallout4Custom.ini.");
            } else if (setting->use == SettingUse::None) {
                say(Verdict::NoEffect, "Never used", setting->note.empty() ? "The game loads this setting, but I found no code in the game that looks at the value." : setting->note);
            } else if (setting->use == SettingUse::Limited) {
                say(Verdict::NoEffect, "Not what it seems", setting->note);
            } else if (!warning.empty()) {
                say(Verdict::Problem, "Bad value", warning);
            } else if (const int clamp = std::atoi(stored.c_str()); clamp > 0 && clamp < 200 && EqualNoCase(setting->key, "iFPSClamp:General")) {
                say(Verdict::Problem, "Not a frame limit", setting->note.empty() ? "It ties the game's speed to the frame rate." : setting->note);
            } else if (!setting->defaultValue.empty() && SameValue(e.key, e.value, setting->defaultValue)) {
                say(Verdict::Works, "Same as default", "This is already the game's built-in value, so the line only matters if another file changes it.");
            } else {
                say(Verdict::Works, "Works", setting->note.empty() ? "The game reads this setting." : setting->note);
            }

            // Unknown settings stay: a mod might read them itself. So do overridden ones: they count again when the
            // later file changes.
            f.removable = f.verdict == Verdict::NoEffect && setting && (setting->use != SettingUse::Limited || f.headline != "Not what it seems");
            f.removable = f.removable || f.headline == "Wrong section";

            const bool applies = setting && !e.shadowed && Feeds(source.role, setting->prefs) &&
                                 !(e.key.front() == 'f' && stored.empty());
            const size_t index = report.findings.size();
            if (applies) {
                const auto [it, first] = winner.try_emplace(setting, index);
                if (!first) {
                    Finding& earlier = report.findings[it->second];
                    if (earlier.verdict == Verdict::Works || earlier.verdict == Verdict::Problem) {
                        const bool plugin = source.role == IniRole::Plugin;
                        if (SameValue(e.key, earlier.value, e.value)) {
                            earlier.headline = "Repeated later";
                            earlier.detail = "The same value is set again in " + Where(sources, s, e.line) + ".";
                        } else if (!plugin) {
                            earlier.verdict = Verdict::NoEffect;
                            earlier.headline = "Overridden";
                            earlier.detail = Where(sources, s, e.line) + " is read later and sets this to \"" + e.value + "\".";
                        } else {
                            earlier.verdict = Verdict::Problem;
                            earlier.headline = "A mod changes this";
                            earlier.detail = Where(sources, s, e.line) + " sets this to \"" + e.value + "\". That file comes with one of your active mods.";
                        }
                    }
                    it->second = index;
                }
            }
            report.findings.push_back(std::move(f));
        }
    }

    if (live) {
        for (Finding& f : report.findings)
            if (f.setting)
                if (const auto value = live(*f.setting))
                    f.live = *value;
        for (const auto& [setting, index] : winner) {
            Finding& f = report.findings[index];
            if (f.verdict != Verdict::Works || f.live.empty() || SameValue(f.key, f.value, f.live))
                continue;
            f.verdict = Verdict::Problem;
            f.headline = "Changed in game";
            f.detail = "The INI files say \"" + f.value + "\", but the game is using \"" + f.live +
                       "\". A mod, the game's own menu or a console command changed it.";
        }
    }
    return report;
}

std::string CleanedIni(const Report& report, const std::vector<IniSource>& sources, size_t source, int* removed)
{
    std::unordered_map<int, const Finding*> off;
    for (const Finding& f : report.findings)
        if (f.source == source && f.removable)
            off.emplace(f.line, &f);
    if (removed)
        *removed = static_cast<int>(off.size());
    std::string out;
    std::string_view text = sources[source].file.text;
    for (int line = 1; !text.empty(); ++line) {
        const size_t end = text.find('\n');
        const std::string_view row = text.substr(0, end == std::string_view::npos ? end : end + 1);
        if (const auto it = off.find(line); it != off.end())
            out += "; [" + it->second->headline + "] ";
        out += row;
        text.remove_prefix(row.size());
    }
    return out;
}

std::string FormatReport(const Report& report, const std::vector<IniSource>& sources)
{
    std::string out = "Fallout 4 INI check\n===================\n";
    for (const Verdict v : { Verdict::Problem, Verdict::NoEffect, Verdict::Unknown, Verdict::Works })
        out += std::string(VerdictName(v)) + ": " + std::to_string(report.Count(v)) + "\n";
    for (size_t s = 0; s < sources.size(); ++s) {
        out += "\n" + sources[s].file.name + "\n" + std::string(sources[s].file.name.size(), '-') + "\n";
        if (!sources[s].file.readable) {
            out += "This file could not be opened.\n";
            continue;
        }
        for (const auto& [source, p] : report.problems)
            if (source == s)
                out += "  line " + std::to_string(p.line) + ": " + p.text + "\n";
        for (const Verdict v : { Verdict::Problem, Verdict::NoEffect, Verdict::Unknown, Verdict::Works }) {
            for (const Finding& f : report.findings) {
                if (f.source != s || f.verdict != v)
                    continue;
                out += "  [" + std::string(VerdictName(v)) + "] line " + std::to_string(f.line) + ": [" + f.section + "] " +
                       f.key + "=" + f.value + "\n";
                if (f.headline != "Works")
                    out += "      " + f.headline + ". " + f.detail + "\n";
                if (!f.live.empty())
                    out += "      In game now: " + f.live + "\n";
            }
        }
    }
    return out;
}

}  // namespace fo4
