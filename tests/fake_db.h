#pragma once
#include "../src/core/function_db.h"

#include <cstring>
#include <string>
#include <vector>

struct FakeFunction {
    uint32_t offset, size;
    std::string name;
    std::vector<uint32_t> uses;
};

// Packs a small function list the way tools/build_database.py does. Functions must be in order of offset.
inline std::vector<char> PackFunctions(const std::vector<FakeFunction>& functions)
{
    std::vector<uint32_t> offsets, sizes, names, files, lines, starts{ 0 }, calls;
    std::string blob(1, '\0');
    for (const FakeFunction& f : functions) {
        offsets.push_back(f.offset);
        sizes.push_back(f.size);
        names.push_back(f.name.empty() ? 0 : static_cast<uint32_t>(blob.size()));
        if (!f.name.empty())
            blob += f.name + '\0';
        files.push_back(0);
        lines.push_back(7);
        calls.insert(calls.end(), f.uses.begin(), f.uses.end());
        starts.push_back(static_cast<uint32_t>(calls.size()));
    }
    const std::string file("src/a.cpp\0", 10);
    std::vector<char> out;
    const auto put = [&out](const void* p, size_t n) { out.insert(out.end(), static_cast<const char*>(p), static_cast<const char*>(p) + n); };
    const uint32_t head[] = { 1, static_cast<uint32_t>(functions.size()), static_cast<uint32_t>(calls.size()), 1,
                              static_cast<uint32_t>(blob.size()), static_cast<uint32_t>(file.size()) };
    char commit[40] = "abc";
    put("F4FX", 4);
    put(head, sizeof head);
    put(commit, sizeof commit);
    for (const auto* v : { &offsets, &sizes, &names, &files, &lines, &starts, &calls })
        put(v->data(), v->size() * 4);
    put(blob.data(), blob.size());
    put(file.data(), file.size());
    return out;
}
