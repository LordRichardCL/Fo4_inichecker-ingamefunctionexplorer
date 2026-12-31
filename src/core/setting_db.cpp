#include "setting_db.h"

#include "ini_file.h"

#include <charconv>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace fo4 {

static std::vector<std::string_view> Split(std::string_view text, char separator)
{
    std::vector<std::string_view> parts;
    for (;;) {
        const size_t end = text.find(separator);
        parts.push_back(text.substr(0, end));
        if (end == std::string_view::npos)
            return parts;
        text.remove_prefix(end + 1);
    }
}

static uint32_t Hex(std::string_view text)
{
    uint32_t value = 0;
    std::from_chars(text.data(), text.data() + text.size(), value, 16);
    return value;
}

bool SettingDatabase::Load(const std::string& path)
{
    std::ifstream in(std::filesystem::path(path), std::ios::binary);
    if (!in)
        return false;
    const std::string text((std::istreambuf_iterator<char>(in)), {});
    return Parse(text);
}

bool SettingDatabase::Parse(std::string_view text)
{
    settings_.clear();
    for (std::string_view row : Split(text, '\n')) {
        if (!row.empty() && row.back() == '\r')
            row.remove_suffix(1);
        if (row.empty() || row.front() == '#')
            continue;
        const auto cells = Split(row, '\t');
        if (cells.size() < 7)
            return false;
        SettingInfo s;
        s.key = std::string(cells[0]);
        s.offset = Hex(cells[1]);
        s.prefs = cells[2] == "prefs";
        s.use = cells[3] == "read" ? SettingUse::Read
              : cells[3] == "none" ? SettingUse::None
              : cells[3] == "limited" ? SettingUse::Limited : SettingUse::Unsure;
        s.defaultValue = std::string(cells[4]);
        if (!cells[5].empty())
            for (std::string_view reader : Split(cells[5], ','))
                s.readers.push_back(Hex(reader));
        s.note = std::string(cells[6]);
        s.startOnly = cells.size() > 7 && cells[7] == "start";
        settings_.push_back(std::move(s));
    }
    Index();
    return !settings_.empty();
}

void SettingDatabase::Index()
{
    byOffset_.clear();
    byName_.clear();
    for (size_t i = 0; i < settings_.size(); ++i) {
        byOffset_[settings_[i].offset] = i;
        if (!settings_[i].key.empty())
            byName_.emplace(Lower(settings_[i].Name()), i);
    }
}

const SettingInfo* SettingDatabase::ByOffset(uint32_t offset) const
{
    const auto it = byOffset_.find(offset);
    return it == byOffset_.end() ? nullptr : &settings_[it->second];
}

std::vector<const SettingInfo*> SettingDatabase::FindName(std::string_view name) const
{
    std::vector<const SettingInfo*> found;
    const auto [first, last] = byName_.equal_range(Lower(name));
    for (auto it = first; it != last; ++it)
        found.push_back(&settings_[it->second]);
    return found;
}

const SettingInfo* SettingDatabase::Find(std::string_view name, std::string_view section) const
{
    const SettingInfo* loose = nullptr;
    for (const SettingInfo* s : FindName(name)) {
        if (s->key.find(':') == std::string::npos)
            loose = s;
        else if (EqualNoCase(s->Section(), section))
            return s;
    }
    return loose;
}

void SettingDatabase::Learn(uint32_t offset, std::string key, bool prefs)
{
    const auto it = byOffset_.find(offset);
    if (it != byOffset_.end()) {
        SettingInfo& s = settings_[it->second];
        if (s.key != key) {
            const std::string oldName = Lower(s.Name());
            s.key = std::move(key);
            if (Lower(s.Name()) != oldName)
                byName_.emplace(Lower(s.Name()), it->second);
        }
        s.prefs = prefs;
        return;
    }
    SettingInfo s;
    s.key = std::move(key);
    s.offset = offset;
    s.prefs = prefs;
    settings_.push_back(std::move(s));
    byOffset_[offset] = settings_.size() - 1;
    byName_.emplace(Lower(settings_.back().Name()), settings_.size() - 1);
}

}  // namespace fo4
