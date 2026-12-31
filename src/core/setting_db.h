#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace fo4 {

enum class SettingUse {
    Read,      // some game code reads it
    None,      // no game code reads it
    Limited,   // read, but it does not do what its name suggests; see the note
    Unsure,
};

struct SettingInfo {
    std::string key;                 // "name:Section"; "name" when the section isn't known; may be empty
    uint32_t offset = 0;             // of the setting object, from the start of Fallout4.exe
    bool prefs = false;              // belongs to the Prefs collection
    SettingUse use = SettingUse::Unsure;
    std::string defaultValue;        // empty when not known
    std::vector<uint32_t> readers;   // offsets of the functions that read it
    std::string note;
    bool startOnly = false;          // only read while the game starts, so changing it later does nothing

    std::string_view Name() const { return std::string_view(key).substr(0, key.find(':')); }
    std::string_view Section() const
    {
        const size_t colon = key.find(':');
        return colon == std::string::npos ? std::string_view{} : std::string_view(key).substr(colon + 1);
    }
};

class SettingDatabase {
public:
    bool Load(const std::string& path);
    bool Parse(std::string_view text);

    const std::vector<SettingInfo>& All() const { return settings_; }
    const SettingInfo* ByOffset(uint32_t offset) const;
    // Exact "name:Section", or a setting of that name whose section isn't known.
    const SettingInfo* Find(std::string_view name, std::string_view section) const;
    std::vector<const SettingInfo*> FindName(std::string_view name) const;

    // The running game knows every setting's real key and collection. Takes those over.
    void Learn(uint32_t offset, std::string key, bool prefs);
    bool Complete() const { return complete_; }        // true once the game's own list was taken over
    void SetComplete() { complete_ = true; }

private:
    void Index();
    std::vector<SettingInfo> settings_;
    std::unordered_map<uint32_t, size_t> byOffset_;
    std::unordered_multimap<std::string, size_t> byName_;
    bool complete_ = false;
};

}  // namespace fo4
