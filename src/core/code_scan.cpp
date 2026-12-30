#include "code_scan.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <unordered_map>

#include "hde64.h"

namespace fo4 {

template <class T>
static T ReadAs(const uint8_t* p)
{
    T value;
    std::memcpy(&value, p, sizeof value);
    return value;
}

bool DecodeJump(const uint8_t* code, uint64_t address, uint64_t& target, uint64_t& slot)
{
    target = slot = 0;
    if (code[0] == 0xE9) {                                             // jmp rel32
        target = address + 5 + ReadAs<int32_t>(code + 1);
        return true;
    }
    if (code[0] == 0xFF && code[1] == 0x25) {                          // jmp [rip+disp32]
        slot = address + 6 + ReadAs<int32_t>(code + 2);
        return true;
    }
    if (code[0] == 0x48 && code[1] == 0xB8 && code[10] == 0xFF && code[11] == 0xE0) {   // mov rax, imm64; jmp rax
        target = ReadAs<uint64_t>(code + 2);
        return true;
    }
    return false;
}

std::vector<CodePatch> FindPatches(const uint8_t* image, uint64_t imageSize, uint64_t address,
                                   const FunctionDatabase& functions, const OwnerOf& owner,
                                   std::atomic<uint32_t>* progress)
{
    std::vector<CodePatch> found;
    const auto inside = [&](uint64_t a) { return a >= address && a < address + imageSize; };

    for (uint32_t f = 0; f < functions.Count(); ++f) {
        if (progress)
            progress->store(f, std::memory_order_relaxed);
        const uint32_t start = functions.Offset(f), size = functions.Size(f);
        if (uint64_t(start) + size + 16 > imageSize)
            continue;
        for (uint32_t at = 0; at < size;) {
            const uint8_t* code = image + start + at;
            const uint64_t here = address + start + at;
            uint64_t target = 0, slot = 0;
            uint32_t length = 0;

            if ((code[0] == 0xE8 || code[0] == 0xE9) && at + 5 <= size) {
                target = here + 5 + ReadAs<int32_t>(code + 1);
                length = 5;
            } else if (code[0] == 0xFF && (code[1] == 0x25 || code[1] == 0x15) && at + 6 <= size) {
                // Normal code jumps through the exe's import table. A patch keeps its target beside the jump, or
                // outside the exe.
                slot = here + 6 + ReadAs<int32_t>(code + 2);
                if (slot >= here && slot + 8 <= here + 16 && inside(slot + 7))
                    target = ReadAs<uint64_t>(image + (slot - address));
                length = 6;
            } else if (at == 0 && size >= 12 && DecodeJump(code, here, target, slot)) {
                length = 12;
            } else {
                hde64s instruction;
                length = hde64_disasm(code, &instruction);
                if (length == 0 || (instruction.flags & F_ERROR))
                    break;                                             // data, or an instruction the decoder doesn't know
            }

            if (target && !inside(target)) {
                std::string name = owner(target);
                if (!name.empty()) {
                    const bool whole = at == 0 && code[0] != 0xE8 && !(code[0] == 0xFF && code[1] == 0x15);
                    found.push_back({ f, start + at, whole ? CodePatch::Function : CodePatch::Call, std::move(name), {} });
                    if (whole)
                        break;                                         // the rest no longer runs from here
                }
            }
            at += length;
        }
    }
    if (progress)
        progress->store(functions.Count(), std::memory_order_relaxed);
    return found;
}

const char* KindName(CodePatch::Kind kind)
{
    return kind == CodePatch::Function ? "Whole function" : kind == CodePatch::Call ? "A call inside it" : "Class table entry";
}

std::vector<ClassTable> ParseTables(std::string_view text)
{
    std::vector<ClassTable> tables;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view row = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (!row.empty() && row.back() == '\r')
            row.remove_suffix(1);
        const size_t tab = row.find('\t');
        uint32_t offset = 0;
        if (row.starts_with('#') || tab == std::string_view::npos ||
            std::from_chars(row.data(), row.data() + tab, offset, 16).ec != std::errc{})
            continue;
        tables.push_back({ offset, std::string(row.substr(tab + 1)) });
    }
    std::sort(tables.begin(), tables.end(), [](const ClassTable& a, const ClassTable& b) { return a.offset < b.offset; });
    return tables;
}

void AddTablesFromTypes(const uint8_t* image, uint64_t imageSize, uint64_t address, uint32_t from, uint32_t to,
                        const std::function<std::string(const std::string&)>& plain, std::vector<ClassTable>& tables)
{
    // Before each table is a pointer to a record that points to the class's name and, as a safeguard, to itself.
    struct Locator { uint32_t signature, part, constructor, type, hierarchy, self; };
    const size_t known = tables.size();            // sorted, from the decompilation
    std::unordered_map<uint32_t, std::string> names;
    const uint64_t end = std::min<uint64_t>(to, imageSize);
    for (uint64_t at = (from + 7ull) & ~7ull; at + 16 <= end; at += 8) {
        const uint64_t record = ReadAs<uint64_t>(image + at) - address;
        if (record >= imageSize || record + sizeof(Locator) > imageSize || record % 4)
            continue;
        const Locator l = ReadAs<Locator>(image + record);
        if (l.signature != 1 || l.self != record || l.type + 0x14ull > imageSize)
            continue;
        const auto [name, isNew] = names.try_emplace(l.type);
        if (isNew) {
            const char* text = reinterpret_cast<const char*>(image + l.type + 0x10);
            const size_t length = strnlen(text, std::min<uint64_t>(4096, imageSize - l.type - 0x10));
            const std::string_view decorated(text, length);     // ".?AVActor@@" or ".?AUThing@@"
            if (decorated.starts_with(".?A") && length > 6)
                name->second = plain("??_7" + std::string(decorated.substr(4)) + "6B@");
        }
        if (name->second.empty())
            continue;
        ClassTable t{ static_cast<uint32_t>(at + 8), name->second };
        const auto first = tables.begin(), last = first + static_cast<std::ptrdiff_t>(known);
        const auto old = std::lower_bound(first, last, t.offset, [](const ClassTable& a, uint32_t o) { return a.offset < o; });
        if (l.part) {
            // One of the class's further tables. The decompilation often knows which base class it is for.
            const size_t base = old != last && old->offset == t.offset ? old->name.find(" (as ") : std::string::npos;
            char part[24];
            std::snprintf(part, sizeof part, " (part at +%X)", l.part);
            t.name += base != std::string::npos ? old->name.substr(base) : part;
        }
        if (old != last && old->offset == t.offset)
            old->name = std::move(t.name);
        else
            tables.push_back(std::move(t));
    }
    std::sort(tables.begin(), tables.end(), [](const ClassTable& a, const ClassTable& b) { return a.offset < b.offset; });
}

void ReadTables(const uint8_t* image, uint64_t imageSize, uint64_t address, const FunctionDatabase& functions,
                const std::vector<ClassTable>& tables, const OwnerOf& owner, std::vector<TableEntry>& entries,
                std::vector<CodePatch>& patches)
{
    entries.clear();
    if (!functions.Count())
        return;
    const uint32_t last = functions.Count() - 1;
    const uint64_t codeStart = address + functions.Offset(0), codeEnd = address + functions.Offset(last) + functions.Size(last);
    for (uint32_t t = 0; t < tables.size(); ++t) {
        const uint64_t limit = t + 1 < tables.size() ? tables[t + 1].offset : imageSize;
        for (uint32_t slot = 0; slot < 1024; ++slot) {
            const uint64_t at = tables[t].offset + slot * 8ull;
            if (at + 8 > limit || at + 8 > imageSize)
                break;
            const uint64_t target = ReadAs<uint64_t>(image + at);
            if (target >= codeStart && target < codeEnd) {
                const uint32_t f = functions.Find(static_cast<uint32_t>(target - address));
                if (f != FunctionDatabase::npos && address + functions.Offset(f) == target)
                    entries.push_back({ f, t, slot });
                continue;                      // a small piece without a name of its own
            }
            // After a table comes something that isn't code. Code outside the exe is a mod's.
            if (target >= address && target < address + imageSize)
                break;
            std::string name = owner(target);
            if (name.empty())
                break;
            patches.push_back({ FunctionDatabase::npos, static_cast<uint32_t>(at), CodePatch::Table, std::move(name),
                                tables[t].name + ", entry " + std::to_string(slot) });
        }
    }
    std::sort(entries.begin(), entries.end(), [](const TableEntry& a, const TableEntry& b) {
        return a.function != b.function ? a.function < b.function : a.table != b.table ? a.table < b.table : a.slot < b.slot;
    });
}

void FunctionBounds::Read(const uint8_t* image, uint64_t imageSize)
{
    bounds_.clear();
    const auto number = [&](uint64_t at) {
        uint32_t n = 0;
        if (at + 4 <= imageSize)
            std::memcpy(&n, image + at, 4);
        return n;
    };
    const uint64_t header = number(0x3C);
    if (number(header) != 0x4550 || (number(header + 24) & 0xFFFF) != 0x20B)     // "PE", 64-bit
        return;
    const uint64_t list = number(header + 24 + 112 + 3 * 8), size = number(header + 24 + 112 + 3 * 8 + 4);
    if (!list || list + size > imageSize)
        return;
    for (uint64_t at = list; at + 12 <= list + size; at += 12) {
        const uint32_t begin = number(at), end = number(at + 4), unwind = number(at + 8);
        if (!begin || end <= begin)
            continue;
        const bool more = unwind & 1 || (unwind < imageSize && image[unwind] >> 3 & 4);   // a further piece of the one before
        if (more && !bounds_.empty() && bounds_.back().second == begin)
            bounds_.back().second = end;
        else if (!more)
            bounds_.emplace_back(begin, end);
    }
    std::sort(bounds_.begin(), bounds_.end());
}

FunctionBounds::Place FunctionBounds::At(uint32_t offset) const
{
    auto after = std::upper_bound(bounds_.begin(), bounds_.end(), std::make_pair(offset, ~0u));
    if (after == bounds_.begin())
        return Unlisted;
    --after;
    return after->first == offset ? Start : offset < after->second ? Inside : Unlisted;
}

bool CanDetour(const uint8_t* code, uint32_t size, std::string& reason)
{
    if (size < 5) {
        reason = "This function is too small to count.";
        return false;
    }
    uint32_t moved = 0;
    bool first = true;
    for (uint32_t at = 0; at < size;) {
        hde64s i;
        const uint32_t length = hde64_disasm(code + at, &i);
        if (length == 0 || (i.flags & F_ERROR)) {
            if (at < 5) {
                reason = "The start of this function can't be decoded safely.";
                return false;
            }
            break;
        }
        if (moved < 5) {
            moved += length;
            first = false;
        }
        // A jump back into the bytes that get replaced would land in the middle of the new jump.
        const bool shortJump = i.opcode == 0xEB || (i.opcode & 0xF0) == 0x70 || (i.opcode & 0xFC) == 0xE0;
        const bool nearJump = i.opcode == 0xE9 || (i.opcode == 0x0F && (i.opcode2 & 0xF0) == 0x80);
        if (shortJump || nearJump) {
            const int64_t offset = shortJump ? static_cast<int8_t>(i.imm.imm8) : static_cast<int32_t>(i.imm.imm32);
            const int64_t target = static_cast<int64_t>(at) + length + offset;
            if (target > 0 && target < 16) {
                reason = "This function loops back into its own first bytes, so counting it could crash the game.";
                return false;
            }
        }
        at += length;
    }
    if (first || moved < 5) {
        reason = "This function is too small to count.";
        return false;
    }
    return true;
}

}  // namespace fo4
