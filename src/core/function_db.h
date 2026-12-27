#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fo4 {

// Every function of Fallout4.exe 1.10.163: where it is, what it's called, and which functions it refers to.
// Functions are identified by their index; offsets are from the start of the exe in memory.
class FunctionDatabase {
public:
    static constexpr uint32_t npos = ~0u;

    bool Load(const std::string& path, std::string& error);
    bool Parse(std::vector<char> data, std::string& error);

    uint32_t Count() const { return count_; }
    uint32_t Offset(uint32_t i) const { return offsets_[i]; }
    uint32_t Size(uint32_t i) const { return sizes_[i]; }
    std::string Name(uint32_t i) const;                // "sub_<offset>" when unnamed
    bool Named(uint32_t i) const { return names_[i] != 0; }
    std::string_view SourceFile(uint32_t i) const { return files_[fileOf_[i]]; }
    std::string SourceUrl(uint32_t i) const;           // the function's line in the decomp on GitHub

    uint32_t Find(uint32_t offset) const;              // the function that contains this offset, or npos
    std::span<const uint32_t> Uses(uint32_t i) const { return { calls_ + starts_[i], starts_[i + 1] - starts_[i] }; }
    std::span<const uint32_t> UsedBy(uint32_t i) const { return { users_.data() + userStarts_[i], userStarts_[i + 1] - userStarts_[i] }; }

    // Words must all occur, in any order and case. An address ("140d38e60", "0xD38E60") finds that function.
    std::vector<uint32_t> Search(std::string_view text, size_t limit, size_t* total = nullptr) const;

private:
    std::vector<char> data_;
    uint32_t count_ = 0;
    const uint32_t *offsets_ = nullptr, *sizes_ = nullptr, *names_ = nullptr, *fileOf_ = nullptr, *lines_ = nullptr,
                   *starts_ = nullptr, *calls_ = nullptr;
    const char* blob_ = nullptr;
    std::string lower_;                                // the names again, in lower case, for searching
    std::vector<std::string_view> files_;
    std::vector<uint32_t> userStarts_, users_;
    std::string commit_;
};

}  // namespace fo4
