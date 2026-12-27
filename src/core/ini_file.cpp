#include "ini_file.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <unordered_map>

namespace fo4 {

static char LowerChar(char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; }

std::string Lower(std::string_view text)
{
    std::string out(text);
    for (char& c : out)
        c = LowerChar(c);
    return out;
}

std::string HideUserNames(std::string_view text)
{
    const std::string lower = Lower(text);
    std::string out;
    size_t done = 0;
    for (size_t at = 0; (at = lower.find("users", at)) != std::string::npos;) {
        at += 5;
        const auto slash = [&](size_t i) { return i < text.size() && (text[i] == '\\' || text[i] == '/'); };
        if (at < 6 || !slash(at - 6) || !slash(at))
            continue;
        const size_t name = at + 1, end = text.find_first_of("\\/\r\n", name);
        out += text.substr(done, name - done);
        out += "...";
        done = at = end == std::string_view::npos ? text.size() : end;
    }
    return out + std::string(text.substr(done));
}

std::string_view Trim(std::string_view text)
{
    const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!text.empty() && space(text.front()))
        text.remove_prefix(1);
    while (!text.empty() && space(text.back()))
        text.remove_suffix(1);
    return text;
}

bool EqualNoCase(std::string_view a, std::string_view b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (LowerChar(a[i]) != LowerChar(b[i]))
            return false;
    return true;
}

IniFile ParseIni(std::string name, std::string_view text)
{
    IniFile file;
    file.name = std::move(name);
    file.readable = true;
    file.text = std::string(text);

    bool firstHidden = false;
    if (text.starts_with("\xEF\xBB\xBF")) {
        text.remove_prefix(3);
        // Windows takes the mark for part of the first line, so a [section] there isn't one.
        if (Trim(text.substr(0, text.find('\n'))).starts_with('[')) {
            firstHidden = true;
            file.problems.push_back({ 1, "This file is saved as \"UTF-8 with BOM\", and Windows can't see the first "
                                         "[section] in such a file. Save it as plain UTF-8 or ANSI, or leave the first "
                                         "line empty." });
        }
    } else if (text.starts_with("\xFF\xFE") || text.starts_with("\xFE\xFF")) {
        file.problems.push_back({ 1, "This file is saved as UTF-16. This tool can't read it; save it as ANSI or UTF-8." });
        return file;
    }

    // Windows searches the first [section] with the right name, and there the first line with the right key.
    std::unordered_map<std::string, int> firstSection;   // section -> number of the block that counts
    std::unordered_map<std::string, int> firstKey;       // section \n key -> line
    std::string section;
    int block = 0, line = 0;
    bool inSection = false, blockCounts = false;

    while (!text.empty()) {
        const size_t end = text.find('\n');
        const std::string_view row = Trim(text.substr(0, end));
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        ++line;
        if (row.empty() || row.front() == ';')
            continue;

        if (row.front() == '[') {
            const size_t close = row.find(']');
            if (close == std::string_view::npos)
                file.problems.push_back({ line, "This [section] line has no closing bracket." });
            section = std::string(Trim(row.substr(1, close == std::string_view::npos ? close : close - 1)));
            inSection = true;
            ++block;
            if (firstHidden && block == 1) {
                blockCounts = false;
                continue;
            }
            blockCounts = firstSection.try_emplace(Lower(section), block).first->second == block;
            continue;
        }

        const size_t equals = row.find('=');
        if (equals == std::string_view::npos) {
            if (!row.starts_with("//") && !row.starts_with("#"))
                file.problems.push_back({ line, "This line has no \"=\", so it sets nothing: " + std::string(row.substr(0, 80)) });
            continue;
        }

        IniEntry entry;
        entry.line = line;
        entry.section = section;
        entry.key = std::string(Trim(row.substr(0, equals)));
        std::string_view value = Trim(row.substr(equals + 1));
        if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.front() == value.back())
            value = value.substr(1, value.size() - 2);
        entry.value = std::string(value);

        if (!inSection) {
            file.problems.push_back({ line, "This line is above the first [section], so the game can't find it: " + entry.key });
            continue;
        }
        const std::string id = Lower(section) + '\n' + Lower(entry.key);
        const auto found = firstKey.find(id);
        if (firstHidden && block == 1) {
            entry.shadowed = entry.hiddenByFormat = true;
        } else if (!blockCounts) {
            entry.shadowed = entry.repeatedSection = true;
            entry.shadowedBy = found == firstKey.end() ? 0 : found->second;
        } else if (found != firstKey.end()) {
            entry.shadowed = true;
            entry.shadowedBy = found->second;
        } else {
            firstKey.emplace(id, line);
        }
        file.entries.push_back(std::move(entry));
    }
    return file;
}

bool ReadFile(const std::string& path, std::string& text)
{
    std::ifstream in(std::filesystem::path(path), std::ios::binary);
    if (!in)
        return false;
    text.assign(std::istreambuf_iterator<char>(in), {});
    return true;
}

IniFile LoadIni(std::string name, const std::string& path)
{
    std::string text;
    if (!ReadFile(path, text)) {
        IniFile file;
        file.name = std::move(name);
        return file;
    }
    return ParseIni(std::move(name), text);
}

}  // namespace fo4
