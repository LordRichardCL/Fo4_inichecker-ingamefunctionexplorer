#pragma once
#include "function_db.h"

#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace fo4 {

// A place where the game's code was changed to run something outside Fallout4.exe.
struct CodePatch {
    enum Kind {
        Function,             // the function itself is replaced
        Call,                 // one call or jump inside it leads elsewhere
        Table,                // an entry of a class's function table leads elsewhere
    };
    uint32_t function = FunctionDatabase::npos;   // index in the FunctionDatabase; npos for Table
    uint32_t offset = 0;      // of the changed instruction or entry, from the start of the exe
    Kind kind = Function;
    std::string owner;        // the DLL it leads to
    std::string entry;        // for Table: the class and the number of the entry
};

const char* KindName(CodePatch::Kind kind);

// Where a class keeps its list of virtual functions.
struct ClassTable {
    uint32_t offset = 0;
    std::string name;
};
std::vector<ClassTable> ParseTables(std::string_view text);

// Adds the tables that the exe's own type information (RTTI) names, looking between two offsets. plain turns a
// decorated name such as "??_7Actor@@6B@" into a readable one.
void AddTablesFromTypes(const uint8_t* image, uint64_t imageSize, uint64_t address, uint32_t from, uint32_t to,
                        const std::function<std::string(const std::string&)>& plain, std::vector<ClassTable>& tables);

struct TableEntry {
    uint32_t function = 0;    // index in the FunctionDatabase
    uint32_t table = 0;       // index in the list of tables
    uint32_t slot = 0;
};

// Says who owns an address outside the exe. Empty: not runnable code, so not a patch.
using OwnerOf = std::function<std::string(uint64_t address)>;

// image is the exe as loaded in memory; address is where it is loaded.
std::vector<CodePatch> FindPatches(const uint8_t* image, uint64_t imageSize, uint64_t address,
                                   const FunctionDatabase& functions, const OwnerOf& owner,
                                   std::atomic<uint32_t>* progress = nullptr);

// Reads the class tables in memory. entries comes back sorted by function; changed entries are added to patches.
void ReadTables(const uint8_t* image, uint64_t imageSize, uint64_t address, const FunctionDatabase& functions,
                const std::vector<ClassTable>& tables, const OwnerOf& owner, std::vector<TableEntry>& entries,
                std::vector<CodePatch>& patches);

// If code starts with an unconditional jump, gives its target. slot is where an indirect jump reads its target from,
// or 0; the caller must check that it can be read.
bool DecodeJump(const uint8_t* code, uint64_t address, uint64_t& target, uint64_t& slot);

// Where functions start and end according to the exe itself. Windows needs that list to handle errors, so it's always
// right. Small functions that call nothing aren't in it.
class FunctionBounds {
public:
    enum Place { Start, Inside, Unlisted };
    void Read(const uint8_t* image, uint64_t imageSize);
    size_t Count() const { return bounds_.size(); }
    Place At(uint32_t offset) const;

private:
    std::vector<std::pair<uint32_t, uint32_t>> bounds_;   // sorted
};

// Whether a 5-byte jump can be placed at the start of a function without breaking it. Gives a reason when it can't.
bool CanDetour(const uint8_t* code, uint32_t size, std::string& reason);

}  // namespace fo4
