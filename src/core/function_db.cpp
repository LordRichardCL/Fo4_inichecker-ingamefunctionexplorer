#include "function_db.h"

#include "ini_file.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace fo4 {

namespace {
struct Header {
    char magic[4];
    uint32_t version, functions, calls, files, nameBytes, fileBytes;
    char commit[40];
};
static_assert(sizeof(Header) == 68);
}

bool FunctionDatabase::Load(const std::string& path, std::string& error)
{
    std::ifstream in(std::filesystem::path(path), std::ios::binary | std::ios::ate);
    if (!in) {
        error = "Can't open " + path;
        return false;
    }
    std::vector<char> data(static_cast<size_t>(in.tellg()));
    in.seekg(0);
    in.read(data.data(), static_cast<std::streamsize>(data.size()));
    return Parse(std::move(data), error);
}

bool FunctionDatabase::Parse(std::vector<char> data, std::string& error)
{
    Header h;
    if (data.size() < sizeof h || (std::memcpy(&h, data.data(), sizeof h), std::memcmp(h.magic, "F4FX", 4) != 0)) {
        error = "This isn't a function database.";
        return false;
    }
    const uint64_t numbers = 5ull * h.functions + (h.functions + 1ull) + h.calls;
    if (h.version != 1 || h.functions == 0 || h.nameBytes == 0 || h.fileBytes == 0 ||
        sizeof h + numbers * 4 + h.nameBytes + h.fileBytes != data.size()) {
        error = "The function database is damaged or from another version.";
        return false;
    }
    const uint32_t n = h.functions;
    const uint32_t* p = reinterpret_cast<const uint32_t*>(data.data() + sizeof h);
    const uint32_t *offsets = p, *sizes = p + n, *names = p + 2ull * n, *fileOf = p + 3ull * n, *lines = p + 4ull * n,
                   *starts = p + 5ull * n, *calls = starts + n + 1;
    const char* blob = reinterpret_cast<const char*>(calls + h.calls);
    const char* fileText = blob + h.nameBytes;
    bool good = blob[h.nameBytes - 1] == 0 && fileText[h.fileBytes - 1] == 0 && starts[0] == 0 && starts[n] == h.calls;
    for (uint32_t i = 0; i < n && good; ++i)
        good = names[i] < h.nameBytes && fileOf[i] < h.files && starts[i] <= starts[i + 1] && (i == 0 || offsets[i - 1] < offsets[i]);
    for (uint32_t i = 0; i < h.calls && good; ++i)
        good = calls[i] < n;
    std::vector<std::string_view> files;
    for (const char* f = fileText; f < fileText + h.fileBytes; f += files.back().size() + 1)
        files.emplace_back(f);
    if (!good || files.size() != h.files) {
        error = "The function database is damaged.";
        return false;
    }

    data_ = std::move(data);   // moving a vector keeps its buffer, so the pointers above stay valid
    count_ = n;
    offsets_ = offsets; sizes_ = sizes; names_ = names; fileOf_ = fileOf; lines_ = lines; starts_ = starts; calls_ = calls;
    blob_ = blob;
    files_ = std::move(files);
    commit_.assign(h.commit, strnlen(h.commit, sizeof h.commit));
    lower_ = Lower(std::string_view(blob, h.nameBytes));

    userStarts_.assign(n + 1ull, 0);
    for (uint32_t i = 0; i < h.calls; ++i)
        ++userStarts_[calls[i] + 1ull];
    for (uint32_t i = 0; i < n; ++i)
        userStarts_[i + 1ull] += userStarts_[i];
    users_.resize(h.calls);
    std::vector<uint32_t> next(userStarts_.begin(), userStarts_.end() - 1);
    for (uint32_t i = 0; i < n; ++i)
        for (uint32_t c = starts[i]; c < starts[i + 1]; ++c)
            users_[next[calls[c]]++] = i;
    return true;
}

std::string FunctionDatabase::Name(uint32_t i) const
{
    if (names_[i])
        return blob_ + names_[i];
    char text[24];
    std::snprintf(text, sizeof text, "sub_%X", offsets_[i]);
    return text;
}

std::string FunctionDatabase::SourceUrl(uint32_t i) const
{
    return "https://github.com/momusdigital/f4_decomp/blob/" + commit_ + "/" + std::string(SourceFile(i)) + "#L" +
           std::to_string(lines_[i]);
}

uint32_t FunctionDatabase::Find(uint32_t offset) const
{
    const uint32_t* it = std::upper_bound(offsets_, offsets_ + count_, offset);
    if (it == offsets_)
        return npos;
    const uint32_t i = static_cast<uint32_t>(it - offsets_ - 1);
    return offset - offsets_[i] < sizes_[i] ? i : npos;
}

std::vector<uint32_t> FunctionDatabase::Search(std::string_view text, size_t limit, size_t* total) const
{
    if (total)
        *total = 0;
    const std::string query = Lower(Trim(text));
    std::vector<uint32_t> found;
    if (query.empty() || !count_)
        return found;

    // An address: full (0x140d38e60), or an offset (0xd38e60, sub_d38e60).
    std::string_view digits = query;
    const bool marked = digits.starts_with("0x") || digits.starts_with("sub_");
    if (digits.starts_with("0x"))
        digits.remove_prefix(2);
    else if (digits.starts_with("sub_"))
        digits.remove_prefix(4);
    uint64_t address = 0;
    const auto [end, status] = std::from_chars(digits.data(), digits.data() + digits.size(), address, 16);
    if (status == std::errc{} && end == digits.data() + digits.size() && (marked || digits.size() >= 6)) {
        const uint64_t offset = address >= 0x140000000ull ? address - 0x140000000ull : address;
        const uint32_t i = offset <= 0xFFFFFFFFull ? Find(static_cast<uint32_t>(offset)) : npos;
        if (i != npos) {
            if (total)
                *total = 1;
            return { i };
        }
    }

    std::vector<std::string_view> words;
    for (std::string_view rest = query; !rest.empty();) {
        const size_t space = rest.find(' ');
        if (space != 0)
            words.push_back(rest.substr(0, space));
        rest.remove_prefix(space == std::string_view::npos ? rest.size() : space + 1);
    }
    // The part before the argument list is what people mean by the name, so matches there come first.
    struct Hit { int rank; uint32_t length, index; };
    std::vector<Hit> hits;
    for (uint32_t i = 0; i < count_; ++i) {
        if (!names_[i])
            continue;
        const std::string_view name(lower_.data() + names_[i]);
        bool all = true;
        for (const std::string_view w : words)
            all = all && name.find(w) != std::string_view::npos;
        if (!all)
            continue;
        const std::string_view head = name.substr(0, name.find('('));
        const size_t scope = head.rfind("::");
        const std::string_view last = scope == std::string_view::npos ? head : head.substr(scope + 2);
        bool inHead = true;
        for (const std::string_view w : words)
            inHead = inHead && head.find(w) != std::string_view::npos;
        const int rank = head == query || last == query ? 0 : head.starts_with(words[0]) && inHead ? 1 : inHead ? 2 : 3;
        hits.push_back({ rank, static_cast<uint32_t>(head.size()), i });
    }
    if (total)
        *total = hits.size();
    const auto better = [](const Hit& a, const Hit& b) {
        return a.rank != b.rank ? a.rank < b.rank : a.length != b.length ? a.length < b.length : a.index < b.index;
    };
    const size_t keep = std::min(limit, hits.size());
    std::partial_sort(hits.begin(), hits.begin() + static_cast<std::ptrdiff_t>(keep), hits.end(), better);
    for (size_t i = 0; i < keep; ++i)
        found.push_back(hits[i].index);
    return found;
}

}  // namespace fo4
